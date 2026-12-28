// SPDX-License-Identifier: MPL-2.0
#include "device.h"

#include <ggml-cpu.h>
#include <ggml-vulkan.h>
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace gas {
namespace {
using std::runtime_error;

void check_vulkan_loader() {
    static HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) throw runtime_error("Vulkan loader unavailable");
    static HMODULE plugin = LoadLibraryExW(L"ggml-vulkan.dll", nullptr,
        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!plugin) throw runtime_error("GGML Vulkan plugin unavailable");
}

LUID find_luid(ggml_backend_t backend) {
    ggml_backend_dev_props props{};
    ggml_backend_dev_get_props(ggml_backend_get_device(backend), &props);
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    VkInstance instance = nullptr;
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) throw runtime_error("Vulkan instance failed");
    auto destroy = [](VkInstance v) { vkDestroyInstance(v, nullptr); };
    std::unique_ptr<VkInstance_T, decltype(destroy)> owner(instance, destroy);
    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || !count)
        throw runtime_error("No Vulkan adapters");
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS)
        throw runtime_error("Vulkan enumeration failed");
    LUID luid{};
    int matches = 0;
    for (auto dev : devices) {
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci{};
        pci.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT;
        VkPhysicalDeviceIDProperties id{};
        id.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        id.pNext = props.device_id ? &pci : nullptr;
        VkPhysicalDeviceProperties2 p{};
        p.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p.pNext = &id;
        vkGetPhysicalDeviceProperties2(dev, &p);
        if (std::strcmp(p.properties.deviceName, props.description) != 0) continue;
        if (props.device_id) {
            char address[32];
            std::snprintf(address, sizeof(address), "%04x:%02x:%02x.%x", pci.pciDomain,
                          pci.pciBus, pci.pciDevice, pci.pciFunction);
            if (std::strcmp(address, props.device_id) != 0) continue;
        }
        if (!id.deviceLUIDValid) throw runtime_error("No valid Vulkan LUID");
        static_assert(sizeof(luid) == VK_LUID_SIZE);
        std::memcpy(&luid, id.deviceLUID, sizeof(luid));
        ++matches;
    }
    if (matches != 1) throw runtime_error("Cannot uniquely identify GGML Vulkan adapter");
    return luid;
}
} // namespace

ggml_backend_ptr open_backend(Mode mode, int index) {
    if (mode != Mode::cpu) {
        try {
            check_vulkan_loader();
            if (index < 0 || index >= ggml_backend_vk_get_device_count())
                throw runtime_error("Vulkan device index out of range");
            ggml_backend_ptr backend(ggml_backend_vk_init(index));
            if (!backend) throw runtime_error("GGML Vulkan initialization failed");
            return backend;
        } catch (const std::exception& e) {
            if (mode == Mode::gpu) throw;
            std::cerr << e.what() << ". Using slower CPU DiT.\n";
        }
    }
    ggml_backend_ptr backend(ggml_backend_cpu_init());
    if (!backend) throw runtime_error("GGML CPU initialization failed");
    ggml_backend_cpu_set_n_threads(backend.get(), std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    return backend;
}

int match_dxgi(ggml_backend_t backend, Mode mode) {
    if (ggml_backend_is_cpu(backend)) return -1;
    try {
        const LUID luid = find_luid(backend);
        Microsoft::WRL::ComPtr<IDXGIFactory> factory;
        if (FAILED(CreateDXGIFactory(IID_PPV_ARGS(&factory)))) throw runtime_error("Cannot open DXGI");
        for (int i = 0; ; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
            if (FAILED(factory->EnumAdapters(i, &adapter))) break;
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc)) && desc.AdapterLuid.LowPart == luid.LowPart
                && desc.AdapterLuid.HighPart == luid.HighPart) {
                std::cout << "dxgi=" << i << " luid=" << std::hex << luid.HighPart << '-'
                          << luid.LowPart << std::dec << '\n';
                return i;
            }
        }
        throw runtime_error("Vulkan LUID missing in DXGI");
    } catch (const std::exception& e) {
        if (mode == Mode::gpu) throw;
        std::cerr << e.what() << ". Using slower CPU ONNX.\n";
        return -1;
    }
}
} // namespace gas
