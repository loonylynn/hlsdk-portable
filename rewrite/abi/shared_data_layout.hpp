#pragma once

#include <cstdint>

namespace hlsdk_rewrite::abi {

using EngineStringHandle = std::int32_t;
using EngineBoolean = std::int32_t;
using EngineByte = std::uint8_t;

struct EdictE4C85F3;

struct GlobalVarsE4C85F3 {
    float time, frametime, force_retouch;
    EngineStringHandle mapname, startspot;
    float deathmatch, coop, teamplay, serverflags, found_secrets;
    float v_forward[3], v_up[3], v_right[3];
    float trace_allsolid, trace_startsolid, trace_fraction;
    float trace_endpos[3], trace_plane_normal[3];
    float trace_plane_dist;
    EdictE4C85F3* trace_ent;
    float trace_inopen, trace_inwater;
    std::int32_t trace_hitgroup, trace_flags;
    std::int32_t changelevel, cdAudioTrack, maxClients, maxEntities;
    const char* pStringBase;
    void* pSaveData;
    float vecLandmarkOffset[3];
};

struct EntityVarsE4C85F3 {
    EngineStringHandle classname, globalname;
    float origin[3], oldorigin[3], velocity[3], basevelocity[3];
    float clbasevelocity[3], movedir[3], angles[3], avelocity[3];
    float punchangle[3], v_angle[3], endpos[3], startpos[3];
    float impacttime, starttime;
    std::int32_t fixangle;
    float idealpitch, pitch_speed, ideal_yaw, yaw_speed;
    std::int32_t modelindex;
    EngineStringHandle model;
    std::int32_t viewmodel, weaponmodel;
    float absmin[3], absmax[3], mins[3], maxs[3], size[3];
    float ltime, nextthink;
    std::int32_t movetype, solid, skin, body, effects;
    float gravity, friction;
    std::int32_t light_level, sequence, gaitsequence;
    float frame, animtime, framerate;
    EngineByte controller[4], blending[2];
    float scale;
    std::int32_t rendermode;
    float renderamt, rendercolor[3];
    std::int32_t renderfx;
    float health, frags;
    std::int32_t weapons;
    float takedamage;
    std::int32_t deadflag;
    float view_ofs[3];
    std::int32_t button, impulse;
    EdictE4C85F3* chain;
    EdictE4C85F3* dmg_inflictor;
    EdictE4C85F3* enemy;
    EdictE4C85F3* aiment;
    EdictE4C85F3* owner;
    EdictE4C85F3* groundentity;
    std::int32_t spawnflags, flags, colormap, team;
    float max_health, teleport_time, armortype, armorvalue;
    std::int32_t waterlevel, watertype;
    EngineStringHandle target, targetname, netname, message;
    float dmg_take, dmg_save, dmg, dmgtime;
    EngineStringHandle noise, noise1, noise2, noise3;
    float speed, air_finished, pain_finished, radsuit_finished;
    EdictE4C85F3* pContainingEntity;
    std::int32_t playerclass;
    float maxspeed, fov;
    std::int32_t weaponanim, pushmsec, bInDuck, flTimeStepSound;
    std::int32_t flSwimTime, flDuckTime, iStepLeft;
    float flFallVelocity;
    std::int32_t gamestate, oldbuttons, groupinfo;
    std::int32_t iuser1, iuser2, iuser3, iuser4;
    float fuser1, fuser2, fuser3, fuser4;
    float vuser1[3], vuser2[3], vuser3[3], vuser4[3];
    EdictE4C85F3* euser1;
    EdictE4C85F3* euser2;
    EdictE4C85F3* euser3;
    EdictE4C85F3* euser4;
};

struct AreaLinkE4C85F3 {
    AreaLinkE4C85F3* prev;
    AreaLinkE4C85F3* next;
};

union EntityLeafNumbersE4C85F3 {
    std::int32_t leafnums32[24];
    std::int16_t leafnums16[48];
};

struct EdictE4C85F3 {
    EngineBoolean free;
    std::int32_t serialnumber;
    AreaLinkE4C85F3 area;
    std::int32_t headnode, num_leafs;
    EntityLeafNumbersE4C85F3 leafnums;
    float freetime;
    void* pvPrivateData;
    EntityVarsE4C85F3 v;
};

} // namespace hlsdk_rewrite::abi
