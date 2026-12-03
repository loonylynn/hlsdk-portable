#include "abi/shared_data_layout.hpp"
#include <iostream>
namespace abi = hlsdk_rewrite::abi;
int main() {
    static_assert(sizeof(void*) == 4, "Test must run as i386.");
    abi::EdictE4C85F3 entity{};
    abi::GlobalVarsE4C85F3 globals{};
    entity.free = 0;
    entity.serialnumber = 41;
    entity.pvPrivateData = &entity;
    entity.v.owner = &entity;
    entity.v.pContainingEntity = &entity;
    entity.v.health = 87.5f;
    entity.v.classname = 17;
    globals.maxClients = 1;
    globals.maxEntities = 2048;
    globals.trace_ent = &entity;
    globals.vecLandmarkOffset[2] = 64.0f;
    entity.leafnums.leafnums16[47] = 123;
    if (entity.serialnumber != 41 || entity.pvPrivateData != &entity ||
        entity.v.owner != &entity || entity.v.pContainingEntity != &entity ||
        globals.trace_ent != &entity || globals.maxClients != 1 ||
        globals.maxEntities != 2048 || globals.vecLandmarkOffset[2] != 64.0f ||
        entity.v.health != 87.5f || entity.v.classname != 17 ||
        entity.leafnums.leafnums16[47] != 123) {
        std::cerr << "FAIL: shared-data record access mismatch\n";
        return 1;
    }
    std::cout << "Shared-data ABI record test passed: global state, entity variables, "
                 "edict prefix, pointers, and leaf storage.\n";
    return 0;
}
