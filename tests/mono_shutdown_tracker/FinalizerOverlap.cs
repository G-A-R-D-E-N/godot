using Godot;
using System.Collections.Concurrent;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;

internal static unsafe class DisposeShim
{
    internal static Action<IntPtr, bool, Action>? Handler;
    private static IntPtr original;

    internal static void Install()
    {
        var table = typeof(GodotObject).Assembly.GetType("Godot.NativeInterop.NativeFuncs")?.GetField(
            "_unmanagedCallbacks", BindingFlags.NonPublic | BindingFlags.Static
        ) ?? throw new Exception("Native callback table unavailable.");
        var slot = table.FieldType.GetField(
            "godotsharp_internal_refcounted_disposed", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance
        ) ?? throw new Exception("Native refcounted dispose slot unavailable.");
        var callbacks = table.GetValue(null)!;
        original = (IntPtr)slot.GetValue(callbacks)!;
        slot.SetValue(callbacks, (IntPtr)(delegate* unmanaged<IntPtr, IntPtr, byte, void>)&Hook);
        table.SetValue(null, callbacks);
    }

    [UnmanagedCallersOnly]
    private static void Hook(IntPtr pointer, IntPtr handle, byte finalizer)
    {
        try
        {
            var next = original;
            Handler!(
                pointer,
                finalizer != 0,
                () => ((delegate* unmanaged<IntPtr, IntPtr, byte, void>)next)(pointer, handle, finalizer)
            );
        }
        catch (Exception error)
        {
            GD.PrintErr("FAIL dispose hook threw " + error);
        }
    }

}

internal sealed class TrackerEntry
{
    private static readonly FieldInfo? TrackerSlot = typeof(GodotObject)
        .GetField("_trackerSlot", BindingFlags.NonPublic | BindingFlags.Instance);
    private static readonly FieldInfo? LegacyWeakRef = typeof(GodotObject)
        .GetField("_weakReferenceToSelf", BindingFlags.NonPublic | BindingFlags.Instance);
    private static readonly Type TrackerType = typeof(GodotObject).Assembly.GetType("Godot.DisposablesTracker")
        ?? throw new Exception("DisposablesTracker type unavailable.");
    private static readonly Array? Tables = TrackerSlot != null
        ? (Array?)TrackerType.GetField("GodotObjectInstances", BindingFlags.NonPublic | BindingFlags.Static)?.GetValue(null)
            ?? throw new Exception("Tracker registry unavailable.")
        : null;
    private static readonly FieldInfo? Handles = Tables != null
        ? Tables.GetType().GetElementType()!.GetField("_handles", BindingFlags.NonPublic | BindingFlags.Instance)
            ?? throw new Exception("Tracker handles unavailable.")
        : null;
    private static readonly ConcurrentDictionary<WeakReference<GodotObject>, byte>? LegacyInstances = TrackerSlot == null && LegacyWeakRef != null
        ? (TrackerType.GetProperty("GodotObjectInstances", BindingFlags.NonPublic | BindingFlags.Static)?.GetValue(null)
            ?? TrackerType.GetField("GodotObjectInstances", BindingFlags.NonPublic | BindingFlags.Static)?.GetValue(null)) as ConcurrentDictionary<WeakReference<GodotObject>, byte>
            ?? throw new Exception("Legacy tracker registry unavailable.")
        : null;

    private readonly WeakReference<GodotObject> self;
    private readonly WeakReference<GodotObject>? legacyKey;
    private readonly int table;
    private readonly int slot;

    internal TrackerEntry(GodotObject resource)
    {
        self = new WeakReference<GodotObject>(resource, true);
        if (TrackerSlot != null)
        {
            int value = (int)TrackerSlot.GetValue(resource)! - 1;
            if (value < 0) throw new Exception("GodotObject is not registered.");
            table = value % Tables!.Length;
            slot = value / Tables.Length;
            if (!IsPresent) throw new Exception("GodotObject is not in its tracker slot.");
        }
        else if (LegacyWeakRef != null)
        {
            legacyKey = (WeakReference<GodotObject>?)LegacyWeakRef.GetValue(resource)
                ?? throw new Exception("GodotObject tracker reference unavailable.");
            if (!IsPresent) throw new Exception("GodotObject is not in the tracker registry.");
        }
        else
        {
            throw new Exception("GodotObject tracker field unavailable.");
        }
    }

    internal bool IsPresent =>
        LegacyInstances != null
            ? LegacyInstances.ContainsKey(legacyKey!) && legacyKey!.TryGetTarget(out _)
            : self.TryGetTarget(out GodotObject? resource)
                && ReferenceEquals(((GCHandle[])Handles!.GetValue(Tables!.GetValue(table))!)[slot].Target, resource);

    internal bool IsSweptAfter(TrackerEntry other)
    {
        if (LegacyInstances == null)
            return (table, slot).CompareTo((other.table, other.slot)) > 0;
        var seenOther = false;
        foreach (var key in LegacyInstances.Keys)
        {
            if (ReferenceEquals(key, other.legacyKey)) seenOther = true;
            else if (ReferenceEquals(key, legacyKey)) return seenOther;
        }
        return false;
    }
}

public partial class OverlapResource : RefCounted
{
    protected override void Dispose(bool disposing)
    {
        FinalizerOverlap.BodyEntered(disposing);
        base.Dispose(disposing);
        FinalizerOverlap.BodyExited();
    }
}

public partial class OverlapSentinel : RefCounted
{
    protected override void Dispose(bool disposing)
    {
        base.Dispose(disposing);
        if (disposing) FinalizerOverlap.SentinelReturned();
    }
}

internal static class FinalizerOverlap
{
    private static readonly ManualResetEventSlim Entered = new();
    private static readonly ManualResetEventSlim Started = new();
    private static readonly ManualResetEventSlim Release = new();
    private static readonly ManualResetEventSlim Exited = new();
    private static readonly ManualResetEventSlim Done = new();
    private static readonly ConcurrentDictionary<IntPtr, int> SentinelOrder = new();
    private static readonly HashSet<IntPtr> SentinelPointers = new();
    private static readonly HashSet<IntPtr> SentinelsAfterTarget = new();
    private static readonly List<OverlapSentinel> Sentinels = new();
    private static readonly List<TrackerEntry> SentinelTracked = new();
    private static TrackerEntry? targetTracked;
    private static IntPtr target;
    private static bool preBase;
    private static string label = "overlap";
    private static int sequence, targetCalls, exitOrder, bodyEntries, finalizerEntries, active;
    private static int sentinelReturns, failed, finished, later;

    private static int Next() => Interlocked.Increment(ref sequence);

    private static void Fail(string reason)
    {
        Interlocked.Exchange(ref failed, 1);
        GD.PrintErr($"FAIL {label}: " + reason);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void MakeTarget()
    {
        var resource = new OverlapResource();
        targetTracked = new TrackerEntry(resource);
        target = resource.NativeInstance;
    }

    private static void AddSentinels(int count)
    {
        for (var i = 0; i < count; i++)
        {
            var sentinel = new OverlapSentinel();
            Sentinels.Add(sentinel);
            SentinelPointers.Add(sentinel.NativeInstance);
            SentinelTracked.Add(new TrackerEntry(sentinel));
        }
    }

    private static void PlaceSentinels()
    {
        for (var i = 0; i < 64; i++)
        {
            AddSentinels(8);
            later = SentinelTracked.Count(tracked => tracked.IsSweptAfter(targetTracked!));
            if (later < 4 || SentinelTracked.Count - later < 4) continue;
            for (var s = 0; s < Sentinels.Count; s++)
                if (SentinelTracked[s].IsSweptAfter(targetTracked!))
                    SentinelsAfterTarget.Add(Sentinels[s].NativeInstance);
            return;
        }
        throw new Exception("Sentinels could not be placed around the target.");
    }

    private static void Handle(IntPtr pointer, bool finalizer, Action forward)
    {
        if (pointer == target)
        {
            if (Interlocked.Increment(ref targetCalls) > 1)
            {
                Fail("second native dispose of the target.");
                return;
            }
            if (!preBase)
            {
                Entered.Set();
                if (!Release.Wait(TimeSpan.FromSeconds(15))) Fail("window gate timed out.");
            }
            forward();
        }
        else if (!finalizer && SentinelPointers.Contains(pointer))
        {
            if (!SentinelOrder.TryAdd(pointer, Next())) Fail("second native dispose of a sentinel.");
            Started.Set();
            if (SentinelsAfterTarget.Contains(pointer) && Volatile.Read(ref exitOrder) == 0)
            {
                Fail("shutdown disposed a later object before the target finished disposal.");
                Release.Set();
            }
            forward();
            TryFinish();
        }
        else forward();
    }

    internal static void BodyEntered(bool disposing)
    {
        Interlocked.Increment(ref bodyEntries);
        if (!disposing) Interlocked.Increment(ref finalizerEntries);
        if (Interlocked.Increment(ref active) > 1) Fail("two threads were inside the derived disposal body at once.");
        if (preBase && !disposing && Volatile.Read(ref finalizerEntries) == 1)
        {
            Entered.Set();
            if (!Release.Wait(TimeSpan.FromSeconds(15))) Fail("pre-base gate timed out.");
        }
    }

    internal static void BodyExited()
    {
        Volatile.Write(ref exitOrder, Next());
        Interlocked.Decrement(ref active);
        Exited.Set();
        TryFinish();
    }

    internal static void SentinelReturned()
    {
        Interlocked.Increment(ref sentinelReturns);
        TryFinish();
    }

    private static void TryFinish()
    {
        if (Volatile.Read(ref exitOrder) == 0 || Volatile.Read(ref sentinelReturns) != Sentinels.Count) return;
        if (Interlocked.Exchange(ref finished, 1) != 0) return;
        if (Volatile.Read(ref targetCalls) != 1) Fail("target native dispose count was " + targetCalls + ".");
        if (Volatile.Read(ref bodyEntries) != 1 || Volatile.Read(ref finalizerEntries) != 1)
            Fail($"derived disposal body entries were {bodyEntries}, finalizer entries {finalizerEntries}.");
        if (targetTracked!.IsPresent) Fail("target tracker entry remained.");
        if (SentinelTracked.Any(tracked => tracked.IsPresent)) Fail("sentinel tracker entries remained.");
        if (Volatile.Read(ref failed) == 0)
            GD.Print(
                $"PASS {label}: one owner entered the derived body; one native dispose of the target; shutdown waited "
                + $"for it; {later} of {Sentinels.Count} sentinels followed the target and all were disposed; "
                + "tracker entries removed."
            );
        Done.Set();
    }

    internal static void Start(bool beforeBase)
    {
        preBase = beforeBase;
        label = beforeBase ? "prebase" : "overlap";
        DisposeShim.Handler = Handle;
        DisposeShim.Install();
        AddSentinels(256);
        MakeTarget();
        PlaceSentinels();
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true, true);
        if (!Entered.Wait(TimeSpan.FromSeconds(5))) throw new Exception("Finalizer did not enter its hold point.");
        GD.Print(
            beforeBase
                ? "READY prebase finalizer held before base disposal."
                : "READY overlap finalizer held inside base disposal."
        );
        new Thread(Watch) { IsBackground = true }.Start();
    }

    private static void Watch()
    {
        if (!Started.Wait(TimeSpan.FromSeconds(10))) Fail("shutdown never started disposing tracked objects.");
        Thread.Sleep(750);
        Release.Set();
        if (!Exited.Wait(TimeSpan.FromSeconds(5))) Fail("finalizer did not leave the derived disposal body.");
        if (!Done.Wait(TimeSpan.FromSeconds(5))) Fail("shutdown did not finish disposing tracked objects.");
    }
}

internal static class DisposeRace
{
    private const int Iterations = 20000;
    private const int Threads = 3;

    internal static void Run()
    {
        IntPtr current = IntPtr.Zero;
        int calls = 0, go = 0, done = 0, thrown = 0;
        GodotObject? resource = null;
        string? first = null;
        DisposeShim.Handler = (pointer, finalizer, forward) =>
        {
            if (pointer != Volatile.Read(ref current) || Interlocked.Increment(ref calls) == 1) forward();
        };
        DisposeShim.Install();
        var workers = Enumerable.Range(0, Threads).Select(_ => new Thread(() =>
        {
            for (var iteration = 1; iteration <= Iterations; iteration++)
            {
                while (Volatile.Read(ref go) < iteration) Thread.SpinWait(1);
                try
                {
                    Volatile.Read(ref resource)!.Dispose();
                }
                catch (Exception error)
                {
                    Interlocked.Increment(ref thrown);
                    Interlocked.CompareExchange(ref first, error.GetType().Name + ": " + error.Message, null);
                }
                Interlocked.Increment(ref done);
            }
        }) { IsBackground = true }).ToList();
        workers.ForEach(worker => worker.Start());
        for (var iteration = 1; iteration <= Iterations; iteration++)
        {
            var fresh = new BoxShape3D();
            var tracked = new TrackerEntry(fresh);
            Volatile.Write(ref calls, 0);
            Volatile.Write(ref current, fresh.NativeInstance);
            Volatile.Write(ref resource, fresh);
            Volatile.Write(ref done, 0);
            Volatile.Write(ref go, iteration);
            while (Volatile.Read(ref done) < Threads) Thread.SpinWait(1);
            if (calls != 1 || thrown != 0 || tracked.IsPresent)
            {
                GD.PrintErr(
                    $"FAIL race: iteration {iteration} native disposes {calls}, exceptions {thrown} ({first}), "
                    + $"tracker entry present {tracked.IsPresent}."
                );
                return;
            }
        }
        GD.Print(
            $"PASS race: {Iterations} iterations of {Threads} racing Dispose calls each made one native dispose "
            + "and one tracker removal without exceptions."
        );
    }
}
