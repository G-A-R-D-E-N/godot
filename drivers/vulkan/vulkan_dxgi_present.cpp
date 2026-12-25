/**************************************************************************/
/*  vulkan_dxgi_present.cpp                                               */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "vulkan_dxgi_present.h"

#include "core/config/project_settings.h"
#include "core/os/memory.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/local_vector.h"

#ifdef WINDOWS_ENABLED

bool VulkanDxgiPresent::is_wanted(VkPhysicalDevice p_physical_device) {
	if (!bool(GLOBAL_GET("rendering/rendering_device/vsync/present_through_dxgi"))) {
		return false;
	}
	const uint64_t from_memory = uint64_t(MAX(0, int(GLOBAL_GET("rendering/rendering_device/vsync/present_through_dxgi_from_memory_mb")))) << 20;
	if (p_physical_device == VK_NULL_HANDLE || from_memory == 0) {
		return true;
	}
	VkPhysicalDeviceMemoryProperties properties = {};
	vkGetPhysicalDeviceMemoryProperties(p_physical_device, &properties);
	for (uint32_t i = 0; i < properties.memoryHeapCount; i++) {
		if ((properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 && properties.memoryHeaps[i].size >= from_memory) {
			return true;
		}
	}
	return false;
}

Size2i VulkanDxgiPresent::get_largest_size() {
	static const Size2i largest_size = GLOBAL_GET("rendering/rendering_device/vsync/present_through_dxgi_size");
	return largest_size;
}

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

typedef HRESULT(WINAPI *CreateFactoryFunction)(UINT, REFIID, void **);

struct VulkanDxgiPresent::Data {
	struct Image {
		VkImage vk_image = VK_NULL_HANDLE;
		VkDeviceMemory vk_memory = VK_NULL_HANDLE;
		ComPtr<ID3D11Texture2D> texture;
		uint64_t free_at = 0;
	};

	VkDevice vk_device = VK_NULL_HANDLE;
	HWND window = nullptr;
	PFN_vkGetMemoryWin32HandlePropertiesKHR get_memory_handle_properties = nullptr;
	PFN_vkImportSemaphoreWin32HandleKHR import_semaphore_handle = nullptr;
	VkSemaphore drawn_semaphore = VK_NULL_HANDLE;
	VkSemaphore copied_semaphore = VK_NULL_HANDLE;

	ComPtr<IDXGIFactory5> factory;
	ComPtr<ID3D11Device5> device;
	ComPtr<ID3D11DeviceContext4> context;
	ComPtr<ID3D11Fence> drawn_fence;
	ComPtr<ID3D11Fence> copied_fence;
	ComPtr<IDXGISwapChain1> swap_chain;

	LocalVector<Image> images;
	uint64_t last_picture = 0;
	RECT client = {};
	uint32_t next_image = 0;
	bool can_tear = false;
	bool is_lost = false;
	UINT sync_interval = 0;
	UINT present_flags = 0;
	UINT swap_chain_flags = 0;
};

static bool _create_shared_fence(const VulkanDxgiPresent::Data &p_data, ComPtr<ID3D11Fence> &r_fence, VkSemaphore &r_semaphore) {
	HANDLE handle = nullptr;
	if (FAILED(p_data.device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&r_fence))) || FAILED(r_fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle))) {
		return false;
	}
	VkSemaphoreTypeCreateInfo type_info = {};
	type_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
	type_info.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
	VkSemaphoreCreateInfo semaphore_info = {};
	semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	semaphore_info.pNext = &type_info;
	VkResult err = vkCreateSemaphore(p_data.vk_device, &semaphore_info, nullptr, &r_semaphore);
	if (err == VK_SUCCESS) {
		VkImportSemaphoreWin32HandleInfoKHR import_info = {};
		import_info.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR;
		import_info.semaphore = r_semaphore;
		import_info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D11_FENCE_BIT;
		import_info.handle = handle;
		err = p_data.import_semaphore_handle(p_data.vk_device, &import_info);
	}
	CloseHandle(handle);
	return err == VK_SUCCESS;
}

static DXGI_FORMAT _get_dxgi_format(VkFormat p_format) {
	return p_format == VK_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM : (p_format == VK_FORMAT_R8G8B8A8_UNORM ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_UNKNOWN);
}

bool VulkanDxgiPresent::fits(VkFormat p_format, VkColorSpaceKHR p_color_space) {
	return _get_dxgi_format(p_format) != DXGI_FORMAT_UNKNOWN && p_color_space == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
}

VulkanDxgiPresent *VulkanDxgiPresent::create(VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc, PFN_vkGetPhysicalDeviceProperties2 p_get_properties, void *p_window) {
	VulkanDxgiPresent *present = memnew(VulkanDxgiPresent);
	present->data = memnew(Data);
	if (!present->_initialize(p_physical_device, p_device, p_get_device_proc, p_get_properties, p_window)) {
		memdelete(present);
		return nullptr;
	}
	return present;
}

bool VulkanDxgiPresent::_initialize(VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc, PFN_vkGetPhysicalDeviceProperties2 p_get_properties, void *p_window) {
	Data &d = *data;
	d.vk_device = p_device;
	if (p_window == nullptr || p_get_device_proc == nullptr || p_get_properties == nullptr) {
		return false;
	}
	d.window = HWND(p_window);
	d.get_memory_handle_properties = PFN_vkGetMemoryWin32HandlePropertiesKHR(p_get_device_proc(p_device, "vkGetMemoryWin32HandlePropertiesKHR"));
	d.import_semaphore_handle = PFN_vkImportSemaphoreWin32HandleKHR(p_get_device_proc(p_device, "vkImportSemaphoreWin32HandleKHR"));
	if (d.get_memory_handle_properties == nullptr || d.import_semaphore_handle == nullptr) {
		return false;
	}

	VkPhysicalDeviceIDProperties id_properties = {};
	id_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
	VkPhysicalDeviceProperties2 properties = {};
	properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
	properties.pNext = &id_properties;
	p_get_properties(p_physical_device, &properties);
	if (!id_properties.deviceLUIDValid) {
		return false;
	}

	const HMODULE dxgi_library = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	const HMODULE d3d11_library = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (dxgi_library == nullptr || d3d11_library == nullptr) {
		return false;
	}
	const CreateFactoryFunction create_factory = CreateFactoryFunction((void *)GetProcAddress(dxgi_library, "CreateDXGIFactory2"));
	const PFN_D3D11_CREATE_DEVICE create_device = PFN_D3D11_CREATE_DEVICE((void *)GetProcAddress(d3d11_library, "D3D11CreateDevice"));
	if (create_factory == nullptr || create_device == nullptr || FAILED(create_factory(0, IID_PPV_ARGS(&d.factory)))) {
		return false;
	}
	BOOL can_tear = FALSE;
	d.can_tear = SUCCEEDED(d.factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &can_tear, sizeof(can_tear))) && can_tear;

	LUID luid;
	static_assert(sizeof(luid) == VK_LUID_SIZE);
	memcpy(&luid, id_properties.deviceLUID, sizeof(luid));
	ComPtr<IDXGIAdapter1> adapter;
	if (FAILED(d.factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) {
		return false;
	}
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	if (FAILED(create_device(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)) || FAILED(device.As(&d.device)) || FAILED(context.As(&d.context))) {
		return false;
	}
	ComPtr<IDXGIDevice1> dxgi_device;
	if (SUCCEEDED(device.As(&dxgi_device))) {
		dxgi_device->SetMaximumFrameLatency(16);
	}

	return _create_shared_fence(d, d.drawn_fence, d.drawn_semaphore) && _create_shared_fence(d, d.copied_fence, d.copied_semaphore);
}

bool VulkanDxgiPresent::_create_image(uint32_t p_width, uint32_t p_height, VkFormat p_format) {
	Data &d = *data;
	d.images.push_back(Data::Image());
	Data::Image &image = d.images[d.images.size() - 1];

	D3D11_TEXTURE2D_DESC texture_info = {};
	texture_info.Width = p_width;
	texture_info.Height = p_height;
	texture_info.MipLevels = 1;
	texture_info.ArraySize = 1;
	texture_info.Format = _get_dxgi_format(p_format);
	texture_info.SampleDesc.Count = 1;
	texture_info.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	texture_info.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
	ComPtr<IDXGIResource1> resource;
	HANDLE handle = nullptr;
	if (FAILED(d.device->CreateTexture2D(&texture_info, nullptr, &image.texture)) || FAILED(image.texture.As(&resource)) || FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle))) {
		return false;
	}

	const VkExternalMemoryHandleTypeFlagBits handle_type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
	VkExternalMemoryImageCreateInfo external_info = {};
	external_info.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
	external_info.handleTypes = handle_type;
	VkImageCreateInfo image_info = {};
	image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image_info.pNext = &external_info;
	image_info.imageType = VK_IMAGE_TYPE_2D;
	image_info.format = p_format;
	image_info.extent = { p_width, p_height, 1 };
	image_info.mipLevels = 1;
	image_info.arrayLayers = 1;
	image_info.samples = VK_SAMPLE_COUNT_1_BIT;
	image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
	image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	VkMemoryWin32HandlePropertiesKHR handle_properties = {};
	handle_properties.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
	VkResult err = vkCreateImage(d.vk_device, &image_info, nullptr, &image.vk_image);
	if (err == VK_SUCCESS) {
		err = d.get_memory_handle_properties(d.vk_device, handle_type, handle, &handle_properties);
	}
	if (err == VK_SUCCESS) {
		VkMemoryRequirements requirements = {};
		vkGetImageMemoryRequirements(d.vk_device, image.vk_image, &requirements);
		const uint32_t types = requirements.memoryTypeBits & handle_properties.memoryTypeBits;
		VkMemoryDedicatedAllocateInfo dedicated_info = {};
		dedicated_info.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
		dedicated_info.image = image.vk_image;
		VkImportMemoryWin32HandleInfoKHR import_info = {};
		import_info.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR;
		import_info.pNext = &dedicated_info;
		import_info.handleType = handle_type;
		import_info.handle = handle;
		VkMemoryAllocateInfo allocate_info = {};
		allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocate_info.pNext = &import_info;
		allocate_info.allocationSize = requirements.size;
		while (allocate_info.memoryTypeIndex < VK_MAX_MEMORY_TYPES && (types & (1u << allocate_info.memoryTypeIndex)) == 0) {
			allocate_info.memoryTypeIndex++;
		}
		err = allocate_info.memoryTypeIndex < VK_MAX_MEMORY_TYPES ? vkAllocateMemory(d.vk_device, &allocate_info, nullptr, &image.vk_memory) : VK_ERROR_FEATURE_NOT_PRESENT;
	}
	if (err == VK_SUCCESS) {
		err = vkBindImageMemory(d.vk_device, image.vk_image, image.vk_memory, 0);
	}
	CloseHandle(handle);
	return err == VK_SUCCESS;
}

bool VulkanDxgiPresent::resize(const Size2i &p_size, const Size2i &p_window_size, VkFormat p_format, uint32_t p_images, VkPresentModeKHR p_present_mode) {
	Data &d = *data;
	release_images();
	if (d.is_lost) {
		return false;
	}
	const UINT width = p_size.x;
	const UINT height = p_size.y;
	d.client = { 0, 0, LONG(p_window_size.x), LONG(p_window_size.y) };
	const bool tears = p_present_mode == VK_PRESENT_MODE_IMMEDIATE_KHR && d.can_tear;
	d.sync_interval = p_present_mode == VK_PRESENT_MODE_FIFO_KHR || p_present_mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? 1 : 0;
	d.present_flags = tears ? DXGI_PRESENT_ALLOW_TEARING : 0;
	const UINT buffers = CLAMP(p_images, 2u, 8u);
	if (d.swap_chain == nullptr) {
		d.swap_chain_flags = d.can_tear ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
		DXGI_SWAP_CHAIN_DESC1 info = {};
		info.Width = width;
		info.Height = height;
		info.Format = _get_dxgi_format(p_format);
		info.SampleDesc.Count = 1;
		info.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		info.BufferCount = buffers;
		info.Scaling = get_largest_size() != Size2i() ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
		info.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		info.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
		info.Flags = d.swap_chain_flags;
		if (FAILED(d.factory->CreateSwapChainForHwnd(d.device.Get(), d.window, &info, nullptr, nullptr, &d.swap_chain))) {
			return false;
		}
		d.factory->MakeWindowAssociation(d.window, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
	} else if (FAILED(d.swap_chain->ResizeBuffers(buffers, width, height, _get_dxgi_format(p_format), d.swap_chain_flags))) {
		return false;
	}
	for (uint32_t i = 0; i < p_images; i++) {
		if (!_create_image(width, height, p_format)) {
			release_images();
			return false;
		}
	}
	return true;
}

void VulkanDxgiPresent::_wait_for_copies() {
	Data &d = *data;
	if (d.last_picture == 0) {
		return;
	}
	d.context->ClearState();
	d.context->Flush();
	const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (event != nullptr) {
		if (SUCCEEDED(d.copied_fence->SetEventOnCompletion(d.last_picture, event))) {
			WaitForSingleObject(event, 2000);
		}
		CloseHandle(event);
	}
}

void VulkanDxgiPresent::release_images() {
	Data &d = *data;
	if (d.images.is_empty()) {
		return;
	}
	_wait_for_copies();
	for (Data::Image &image : d.images) {
		vkDestroyImage(d.vk_device, image.vk_image, nullptr);
		vkFreeMemory(d.vk_device, image.vk_memory, nullptr);
	}
	d.images.clear();
	d.next_image = 0;
}

uint32_t VulkanDxgiPresent::get_image_count() const {
	return data->images.size();
}

VkImage VulkanDxgiPresent::get_image(uint32_t p_image) const {
	return data->images[p_image].vk_image;
}

uint32_t VulkanDxgiPresent::take_next_image() {
	const uint32_t image = data->next_image;
	data->next_image = (image + 1) % data->images.size();
	return image;
}

bool VulkanDxgiPresent::fits_window() const {
	RECT client = {};
	GetClientRect(data->window, &client);
	return EqualRect(&client, &data->client);
}

VkSemaphore VulkanDxgiPresent::get_drawn_semaphore() const {
	return data->drawn_semaphore;
}

VkSemaphore VulkanDxgiPresent::get_copied_semaphore() const {
	return data->copied_semaphore;
}

uint64_t VulkanDxgiPresent::get_picture_to_wait_for(uint32_t p_image) const {
	return data->images[p_image].free_at;
}

uint64_t VulkanDxgiPresent::get_next_picture() const {
	return data->last_picture + 1;
}

void VulkanDxgiPresent::_print_how_it_is_shown() const {
	ComPtr<IDXGISwapChainMedia> media;
	DXGI_FRAME_STATISTICS_MEDIA statistics = {};
	const bool known = SUCCEEDED(data->swap_chain.As(&media)) && SUCCEEDED(media->GetFrameStatisticsMedia(&statistics));
	const char *names[] = { "composed by the desktop", "overlay", "not told", "composition failure" };
	const uint32_t mode = uint32_t(statistics.CompositionMode);
	print_line(vformat("[GARDEN_WINDOW] shown=%s", known && mode < 4 ? names[mode] : "unknown"));
}

bool VulkanDxgiPresent::present(uint32_t p_image) {
	Data &d = *data;
	const uint64_t picture = ++d.last_picture;
	Data::Image &image = d.images[p_image];
	image.free_at = picture;
	ComPtr<ID3D11Texture2D> target;
	HRESULT result = d.swap_chain->GetBuffer(0, IID_PPV_ARGS(&target));
	d.context->Wait(d.drawn_fence.Get(), picture);
	if (SUCCEEDED(result)) {
		d.context->CopyResource(target.Get(), image.texture.Get());
	}
	d.context->Signal(d.copied_fence.Get(), picture);
	if (SUCCEEDED(result)) {
		result = d.swap_chain->Present(d.sync_interval, d.present_flags);
	}
	static const bool prints = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	if (unlikely(prints && picture % 5000 == 0)) {
		_print_how_it_is_shown();
	}
	if (FAILED(result)) {
		d.context->Flush();
		d.is_lost = true;
	}
	return !d.is_lost;
}

VulkanDxgiPresent::~VulkanDxgiPresent() {
	release_images();
	vkDestroySemaphore(data->vk_device, data->drawn_semaphore, nullptr);
	vkDestroySemaphore(data->vk_device, data->copied_semaphore, nullptr);
	data->swap_chain.Reset();
	if (data->context != nullptr) {
		data->context->ClearState();
		data->context->Flush();
	}
	memdelete(data);
}

#else

struct VulkanDxgiPresent::Data {};

bool VulkanDxgiPresent::is_wanted(VkPhysicalDevice p_physical_device) {
	return false;
}

Size2i VulkanDxgiPresent::get_largest_size() {
	return Size2i();
}

bool VulkanDxgiPresent::fits(VkFormat p_format, VkColorSpaceKHR p_color_space) {
	return false;
}

VulkanDxgiPresent *VulkanDxgiPresent::create(VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc, PFN_vkGetPhysicalDeviceProperties2 p_get_properties, void *p_window) {
	return nullptr;
}

bool VulkanDxgiPresent::resize(const Size2i &p_size, const Size2i &p_window_size, VkFormat p_format, uint32_t p_images, VkPresentModeKHR p_present_mode) {
	return false;
}

void VulkanDxgiPresent::release_images() {}

uint32_t VulkanDxgiPresent::get_image_count() const {
	return 0;
}

VkImage VulkanDxgiPresent::get_image(uint32_t p_image) const {
	return VK_NULL_HANDLE;
}

uint32_t VulkanDxgiPresent::take_next_image() {
	return 0;
}

bool VulkanDxgiPresent::fits_window() const {
	return true;
}

VkSemaphore VulkanDxgiPresent::get_drawn_semaphore() const {
	return VK_NULL_HANDLE;
}

VkSemaphore VulkanDxgiPresent::get_copied_semaphore() const {
	return VK_NULL_HANDLE;
}

uint64_t VulkanDxgiPresent::get_picture_to_wait_for(uint32_t p_image) const {
	return 0;
}

uint64_t VulkanDxgiPresent::get_next_picture() const {
	return 0;
}

bool VulkanDxgiPresent::present(uint32_t p_image) {
	return false;
}

VulkanDxgiPresent::~VulkanDxgiPresent() {}

#endif
