#include "core/expansion_budget.hpp"
#include <algorithm>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif

namespace frame {

u64 ExpansionBudget::available() {
#if defined(_WIN32)
    MEMORYSTATUSEX stats{};
    stats.dwLength = sizeof(stats);
    if (!GlobalMemoryStatusEx(&stats)) return 0;
    return std::min({stats.ullAvailPageFile, stats.ullAvailPhys, stats.ullAvailVirtual});
#elif defined(__APPLE__)
    const auto host = mach_host_self();
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t len = HOST_VM_INFO64_COUNT;
    const auto result = host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&stats), &len);
    mach_port_deallocate(mach_task_self(), host);
    if (result != KERN_SUCCESS) return 0;
    return (u64(stats.free_count) + stats.inactive_count) * vm_page_size;
#else
    const auto pages = sysconf(_SC_AVPHYS_PAGES);
    const auto bytes = sysconf(_SC_PAGESIZE);
    return pages > 0 && bytes > 0 ? u64(pages) * u64(bytes) : 0;
#endif
}

} // namespace frame
