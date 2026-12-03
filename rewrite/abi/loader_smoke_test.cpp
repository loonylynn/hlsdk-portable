#include "abi/layout_contract.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string>

#include <dlfcn.h>

namespace abi = hlsdk_rewrite::abi;

namespace {

using GiveFnptrsToDllFn = void (*)(const void*, void*);
using GetEntityAPIFn = int (*)(void*, int);
using GetEntityAPI2Fn = int (*)(void*, int*);

struct ServerCallbackTableV140 {
    abi::GenericFunction slots[abi::kGoldSrcServerCallbackCount];
};

bool check_symbol(void* handle, const char* name, void** output) {
    dlerror();
    void* symbol = dlsym(handle, name);
    const char* error = dlerror();
    if (error || !symbol) {
        std::cerr << "MISSING export: " << name;
        if (error) {
            std::cerr << " (" << error << ")";
        }
        std::cerr << '\n';
        return false;
    }

    std::cout << "OK export: " << name << '\n';
    *output = symbol;
    return true;
}

bool all_slots_null(const ServerCallbackTableV140& table) {
    for (std::size_t i = 0; i < abi::kGoldSrcServerCallbackCount; ++i) {
        if (table.slots[i] != nullptr) {
            std::cerr << "Callback slot " << i << " was not cleared\n";
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " /path/to/hlsdk_server_abi_probe.so\n";
        return 2;
    }

    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        std::cerr << "dlopen failed: " << dlerror() << '\n';
        return 1;
    }

    void* give_symbol = nullptr;
    void* legacy_symbol = nullptr;
    void* api2_symbol = nullptr;

    bool ok = true;
    ok = check_symbol(module, "GiveFnptrsToDll", &give_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI", &legacy_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI2", &api2_symbol) && ok;

    if (!ok) {
        dlclose(module);
        return 1;
    }

    const auto give = reinterpret_cast<GiveFnptrsToDllFn>(give_symbol);
    const auto get_legacy = reinterpret_cast<GetEntityAPIFn>(legacy_symbol);
    const auto get_api2 = reinterpret_cast<GetEntityAPI2Fn>(api2_symbol);

    std::array<abi::GenericFunction, abi::kXashEngineFunctionCount> engine_functions{};
    int dummy_global_variables = 0;
    give(engine_functions.data(), &dummy_global_variables);
    std::cout << "OK GiveFnptrsToDll accepted opaque engine/global pointers\n";

    ServerCallbackTableV140 callbacks{};
    std::memset(&callbacks, 0xA5, sizeof(callbacks));

    int version = 140;
    if (get_api2(&callbacks, &version) != 1 || version != 140) {
        std::cerr << "GetEntityAPI2 rejected supported interface version 140\n";
        dlclose(module);
        return 1;
    }
    if (!all_slots_null(callbacks)) {
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI2 accepted version 140 and initialized all 50 slots\n";

    std::memset(&callbacks, 0xA5, sizeof(callbacks));
    if (get_legacy(&callbacks, 140) != 1 || !all_slots_null(callbacks)) {
        std::cerr << "GetEntityAPI failed its version-140 smoke test\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI accepted version 140 and initialized all 50 slots\n";

    version = 999;
    if (get_api2(&callbacks, &version) != 0 || version != 140) {
        std::cerr << "GetEntityAPI2 did not report supported version 140 on mismatch\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI2 reports supported version 140 on mismatch\n";

    if (get_api2(&callbacks, nullptr) != 0 ||
        get_api2(nullptr, &version) != 0) {
        std::cerr << "GetEntityAPI2 did not reject null arguments\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI2 rejects null arguments\n";

    if (dlclose(module) != 0) {
        std::cerr << "dlclose failed: " << dlerror() << '\n';
        return 1;
    }

    std::cout << "Server module entry-point smoke test passed. "
                 "This does not verify in-engine gameplay or callback signatures.\n";
    return 0;
}
