#include "abi/engine_api.hpp"

#include <cmath>
#include <iostream>
#include <string>

namespace abi = hlsdk_rewrite::abi;

namespace {

std::string g_last_print;
int g_print_calls = 0;
int g_time_calls = 0;
int g_precache_calls = 0;

void fake_server_print(const char* message) {
    ++g_print_calls;
    g_last_print = message ? message : "";
}

float fake_engine_time(void) {
    ++g_time_calls;
    return 123.5f;
}

int fake_precache_model(const char* model_path) {
    ++g_precache_calls;
    return (model_path && std::string(model_path) == "models/test.mdl") ? 37 : -1;
}

abi::GenericFunction as_generic(abi::ServerPrintFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

abi::GenericFunction as_generic(abi::EngineTimeFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

abi::GenericFunction as_generic(abi::PrecacheModelFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

} // namespace

int main() {
    abi::XashEngineFunctionsE4C85F3 table{};
    table.slots[static_cast<std::size_t>(abi::XashEngineSlotE4C85F3::ServerPrint)] =
        as_generic(&fake_server_print);
    table.slots[static_cast<std::size_t>(abi::XashEngineSlotE4C85F3::Time)] =
        as_generic(&fake_engine_time);
    table.slots[static_cast<std::size_t>(abi::XashEngineSlotE4C85F3::PrecacheModel)] =
        as_generic(&fake_precache_model);

    const abi::EngineApiE4C85F3 engine(&table);

    if (!engine.valid()) {
        return fail("non-null engine table was reported invalid") ? 0 : 1;
    }

    if (!engine.server_print("clean-room engine bridge test") ||
        g_print_calls != 1 ||
        g_last_print != "clean-room engine bridge test") {
        return fail("ServerPrint wrapper called the wrong slot or passed the wrong message") ? 0 : 1;
    }

    float current_time = 0.0f;
    if (!engine.engine_time(current_time) ||
        g_time_calls != 1 ||
        std::fabs(current_time - 123.5f) > 0.0001f) {
        return fail("Time wrapper called the wrong slot or returned the wrong value") ? 0 : 1;
    }

    int model_index = -1;
    if (!engine.precache_model("models/test.mdl", model_index) ||
        g_precache_calls != 1 ||
        model_index != 37) {
        return fail("PrecacheModel wrapper called the wrong slot or returned the wrong value") ? 0 : 1;
    }

    if (engine.server_print(nullptr) ||
        engine.precache_model(nullptr, model_index)) {
        return fail("wrappers accepted invalid null string arguments") ? 0 : 1;
    }

    abi::XashEngineFunctionsE4C85F3 empty_table{};
    const abi::EngineApiE4C85F3 empty_engine(&empty_table);
    if (empty_engine.server_print("must not print") ||
        empty_engine.engine_time(current_time) ||
        empty_engine.precache_model("models/missing.mdl", model_index)) {
        return fail("wrapper called a missing engine function") ? 0 : 1;
    }

    const abi::EngineApiE4C85F3 null_engine(nullptr);
    if (null_engine.valid() ||
        null_engine.server_print("must not print") ||
        null_engine.engine_time(current_time) ||
        null_engine.precache_model("models/test.mdl", model_index)) {
        return fail("null engine table was not handled safely") ? 0 : 1;
    }

    std::cout << "Engine API bridge test passed: ServerPrint, Time, PrecacheModel, "
                 "null-table and null-slot handling.\n";
    return 0;
}
