using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using Godot.NativeInterop;

#nullable enable

namespace Godot
{
    internal static class DisposablesTracker
    {
        [UnmanagedCallersOnly]
        internal static void OnGodotShuttingDown()
        {
            try
            {
                OnGodotShuttingDownImpl();
            }
            catch (Exception e)
            {
                ExceptionUtils.LogException(e);
            }
            finally
            {
                CloseFinalizerAdmission();
                WaitForInFlightFinalizerDisposals();
                lock (FinalizerAdmissionGate)
                    ShutdownRegistrations.Clear();
            }
        }

        private static void OnGodotShuttingDownImpl()
        {
            bool isStdoutVerbose;

            try
            {
                isStdoutVerbose = OS.IsStdOutVerbose();
            }
            catch (ObjectDisposedException)
            {
                // OS singleton already disposed. Maybe OnUnloading was called twice.
                isStdoutVerbose = false;
            }

            if (isStdoutVerbose)
                GD.Print("Unloading: Draining pending finalizers...");

            GC.Collect(2, GCCollectionMode.Forced, blocking: true, compacting: false);
            bool drained = WaitForPendingFinalizers(DrainWaitMilliseconds);

            List<GodotObject> godotObjects = BeginFinalizerShutdown(out var seen);
            bool settled = WaitForPendingFinalizers(SettleWaitMilliseconds);
            AppendTrackedGodotObjects(godotObjects, seen);

            if (!drained || !settled)
            {
                GD.PrintErr($"DisposablesTracker: finalizers still running after {(drained ? SettleWaitMilliseconds : DrainWaitMilliseconds)} ms; " +
                    "later finalizers skip their native frees.");
            }

            if (isStdoutVerbose)
                GD.Print("Unloading: Disposing tracked instances...");

            // Dispose Godot Objects first, and only then dispose other disposables
            // like StringName, NodePath, Godot.Collections.Array/Dictionary, etc.
            // The Godot Object Dispose() method may need any of the later instances.

            DisposeGodotObjects(godotObjects);
            DrainShutdownRegistrations();

            ReleasingShared = true;
            try
            {
                foreach (IDisposable self in LivingDisposables())
                {
                    try
                    {
                        ShutdownDisposalDepth++;
                        try
                        {
                            self.Dispose();
                        }
                        finally
                        {
                            ShutdownDisposalDepth--;
                        }
                    }
                    catch (Exception e)
                    {
                        ExceptionUtils.LogException(e);
                    }
                }
            }
            finally
            {
                ReleasingShared = false;
            }

            DrainShutdownRegistrations();

            if (isStdoutVerbose)
                GD.Print("Unloading: Finished disposing tracked instances.");
        }

        private const int DrainWaitMilliseconds = 5000;
        private const int SettleWaitMilliseconds = 1000;

        internal static volatile bool ShuttingDown;
        private static readonly object FinalizerAdmissionGate = new();
        private static int InFlightFinalizerDisposals;
        private static List<GodotObject> ShutdownRegistrations = new();
        private static readonly Dictionary<WeakReference<GodotObject>, GodotObject> PendingFinalizerRegistrations = new();
        [ThreadStatic] private static int FinalizerAdmissionDepth;
        [ThreadStatic] private static List<WeakReference<GodotObject>>? PendingFinalizerKeys;
        [ThreadStatic] private static int ShutdownDisposalDepth;

        [ThreadStatic] private static bool ReleasingShared;

        internal static bool DisposingForShutdown => ReleasingShared;

        private static List<GodotObject> BeginFinalizerShutdown(out HashSet<WeakReference<GodotObject>> seen)
        {
            lock (FinalizerAdmissionGate)
            {
                var objects = new List<GodotObject>();
                seen = new HashSet<WeakReference<GodotObject>>();
                AppendTrackedGodotObjects(objects, seen);
                ShuttingDown = true;
                return objects;
            }
        }

        private static void AppendTrackedGodotObjects(List<GodotObject> objects, HashSet<WeakReference<GodotObject>> seen)
        {
            lock (FinalizerAdmissionGate)
            {
                foreach (WeakReference<GodotObject> item in GodotObjectInstances.Keys)
                {
                    if (!PendingFinalizerRegistrations.ContainsKey(item) && seen.Add(item) && item.TryGetTarget(out GodotObject? self))
                        objects.Add(self);
                }
            }
        }

        private static void DisposeGodotObjects(List<GodotObject> objects)
        {
            foreach (GodotObject self in objects)
            {
                try
                {
                    ShutdownDisposalDepth++;
                    try
                    {
                        self.DisposeForShutdown();
                    }
                    finally
                    {
                        ShutdownDisposalDepth--;
                    }
                }
                catch (Exception e)
                {
                    ExceptionUtils.LogException(e);
                }
            }
        }

        private static void DrainShutdownRegistrations()
        {
            while (true)
            {
                WaitForInFlightFinalizerDisposals();
                List<GodotObject> objects;
                lock (FinalizerAdmissionGate)
                {
                    if (ShutdownRegistrations.Count == 0)
                        return;
                    objects = ShutdownRegistrations;
                    ShutdownRegistrations = new List<GodotObject>();
                }
                DisposeGodotObjects(objects);
            }
        }

        internal static bool TryEnterFinalizerDisposal()
        {
            lock (FinalizerAdmissionGate)
            {
                if (ShuttingDown)
                    return false;
                InFlightFinalizerDisposals++;
                FinalizerAdmissionDepth++;
                return true;
            }
        }

        internal static void ExitFinalizerDisposal()
        {
            lock (FinalizerAdmissionGate)
            {
                FinalizerAdmissionDepth--;
                if (FinalizerAdmissionDepth == 0 && PendingFinalizerKeys != null)
                {
                    foreach (WeakReference<GodotObject> key in PendingFinalizerKeys)
                    {
                        if (PendingFinalizerRegistrations.Remove(key, out GodotObject? self) && ShuttingDown)
                            ShutdownRegistrations.Add(self);
                    }
                    PendingFinalizerKeys = null;
                }
                InFlightFinalizerDisposals--;
                Monitor.PulseAll(FinalizerAdmissionGate);
            }
        }

        private static void CloseFinalizerAdmission()
        {
            lock (FinalizerAdmissionGate)
            {
                ShuttingDown = true;
            }
        }

        private static void WaitForInFlightFinalizerDisposals()
        {
            lock (FinalizerAdmissionGate)
            {
                while (InFlightFinalizerDisposals > 0)
                    Monitor.Wait(FinalizerAdmissionGate);
            }
        }

        private sealed class FinalizerWait
        {
            public volatile bool Done;
        }

        private static bool WaitForPendingFinalizers(int timeoutMilliseconds)
        {
            var wait = new FinalizerWait();
            try
            {
                var thread = new Thread(() =>
                {
                    GC.WaitForPendingFinalizers();
                    wait.Done = true;
                })
                {
                    IsBackground = true,
                    Name = "Godot shutdown finalizer wait",
                };
                thread.Start();
            }
            catch (Exception e)
            {
                ExceptionUtils.LogException(e);
                return false;
            }
            var clock = Stopwatch.StartNew();
            while (!wait.Done)
            {
                if (clock.ElapsedMilliseconds >= timeoutMilliseconds)
                    return false;
                Thread.Sleep(1);
            }
            return true;
        }

        private static ConcurrentDictionary<WeakReference<GodotObject>, byte> GodotObjectInstances { get; } =
            new();

        private sealed class WeakSlots
        {
            private readonly object _gate = new();
            private GCHandle[] _handles = new GCHandle[256];
            private int[] _free = new int[256];
            private int _freeCount;
            private int _used;

            public int Add(object target)
            {
                lock (_gate)
                {
                    if (_freeCount > 0)
                    {
                        int slot = _free[--_freeCount];
                        _handles[slot].Target = target;
                        return slot;
                    }
                    if (_used == _handles.Length)
                    {
                        System.Array.Resize(ref _handles, _used * 2);
                        System.Array.Resize(ref _free, _used * 2);
                    }
                    _handles[_used] = GCHandle.Alloc(target, GCHandleType.Weak);
                    return _used++;
                }
            }

            public void Remove(int slot)
            {
                lock (_gate)
                {
                    _handles[slot].Target = null;
                    _free[_freeCount++] = slot;
                }
            }

            public void AppendLiving(List<IDisposable> living)
            {
                lock (_gate)
                {
                    for (int i = 0; i < _used; i++)
                    {
                        if (_handles[i].Target is IDisposable self)
                            living.Add(self);
                    }
                }
            }
        }

        private const int SlotTableBits = 3;
        private static readonly WeakSlots[] OtherInstances = CreateSlotTables();

        private static WeakSlots[] CreateSlotTables()
        {
            var tables = new WeakSlots[1 << SlotTableBits];
            for (int i = 0; i < tables.Length; i++)
                tables[i] = new WeakSlots();
            return tables;
        }

        private static List<IDisposable> LivingDisposables()
        {
            var living = new List<IDisposable>();
            foreach (WeakSlots table in OtherInstances)
                table.AppendLiving(living);
            return living;
        }

        public static void RegisterGodotObject(GodotObject godotObject, out WeakReference<GodotObject>? weakReferenceToSelf)
        {
            lock (FinalizerAdmissionGate)
            {
                var reference = new WeakReference<GodotObject>(godotObject, trackResurrection: true);
                weakReferenceToSelf = reference;
                GodotObjectInstances.TryAdd(reference, 0);
                if (FinalizerAdmissionDepth > 0)
                {
                    PendingFinalizerRegistrations.Add(reference, godotObject);
                    (PendingFinalizerKeys ??= new List<WeakReference<GodotObject>>()).Add(reference);
                }
                else if (ShuttingDown && ShutdownDisposalDepth > 0)
                    ShutdownRegistrations.Add(godotObject);
            }
        }

        public static int RegisterDisposable(IDisposable disposable)
        {
            int table = System.Environment.CurrentManagedThreadId & (OtherInstances.Length - 1);
            return ((OtherInstances[table].Add(disposable) << SlotTableBits) | table) + 1;
        }

        public static void UnregisterGodotObject(GodotObject godotObject, WeakReference<GodotObject> weakReferenceToSelf)
        {
            if (!GodotObjectInstances.TryRemove(weakReferenceToSelf, out _))
                throw new ArgumentException("Godot Object not registered.", nameof(weakReferenceToSelf));
        }

        public static void UnregisterDisposable(ref int trackerSlot)
        {
            int value = Interlocked.Exchange(ref trackerSlot, 0) - 1;
            if (value >= 0)
                OtherInstances[value & (OtherInstances.Length - 1)].Remove(value >> SlotTableBits);
        }
    }

    internal sealed class SharedByText<T>(int sets) where T : class
    {
        private sealed record Entry(string Text, T Value);

        private readonly Entry?[] _entries = new Entry?[sets * 2];
        private readonly int[] _seenOnce = new int[4096];

        public T? Find(string text, out int hash)
        {
            hash = text.GetHashCode();
            int slot = (hash & (sets - 1)) * 2;
            Entry? entry = Volatile.Read(ref _entries[slot]);
            if (entry != null && entry.Text == text)
                return entry.Value;
            entry = Volatile.Read(ref _entries[slot + 1]);
            return entry != null && entry.Text == text ? entry.Value : null;
        }

        public bool IsSecondUse(int hash)
        {
            ref int seen = ref _seenOnce[(hash >> 7) & (_seenOnce.Length - 1)];
            if (seen == hash)
                return true;
            seen = hash;
            return false;
        }

        public void Keep(string text, int hash, T value)
        {
            int slot = (hash & (sets - 1)) * 2;
            if (_entries[slot] != null && (_entries[slot + 1] == null || hash < 0))
                slot++;
            Volatile.Write(ref _entries[slot], new Entry(text, value));
        }
    }
}
