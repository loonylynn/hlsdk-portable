#include "abi/entity_runtime.hpp"

#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
using Runtime = abi::EntityRuntimeE4C85F3<8, 4>;

Runtime* g_runtime = nullptr;
const char* g_event_classname = "test_event_entity";
const char* g_no_event_classname = "no_event_entity";

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    if (handle == 42) return g_event_classname;
    if (handle == 43) return g_no_event_classname;
    return nullptr;
}

void fake_remove_entity(abi::EdictE4C85F3* edict) {
    if (!edict || edict->free != 0) return;
    edict->free = 1;
    ++edict->serialnumber;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

struct Counts {
    int think = 0;
    int use = 0;
    int touch = 0;
    int blocked = 0;
    int callback_errors = 0;
};

struct Context {
    Runtime* runtime = nullptr;
    Counts* counts = nullptr;
    abi::EdictE4C85F3* expected_self = nullptr;
    abi::EdictE4C85F3* expected_other = nullptr;
    bool remove_self = false;
    bool remove_other = false;
    bool expect_null_other = false;
};

bool construct_stub(abi::EntityHandleE4C85F3 handle, void*) noexcept {
    return handle.edict != nullptr;
}

bool spawn_stub(abi::EntityHandleE4C85F3 handle, void*) noexcept {
    return handle.edict != nullptr;
}

Context* context_from(void* opaque) noexcept {
    auto* context = static_cast<Context*>(opaque);
    return context && context->runtime && context->counts ? context : nullptr;
}

void entity_think(abi::EntityHandleE4C85F3 self, void* opaque) noexcept {
    Context* context = context_from(opaque);
    if (!context) return;
    ++context->counts->think;
    if (self.edict != context->expected_self ||
        !context->runtime->lifecycle().resolve(self))
        ++context->counts->callback_errors;
}

void entity_use(abi::EntityHandleE4C85F3 self,
                abi::EntityHandleE4C85F3 other, void* opaque) noexcept {
    Context* context = context_from(opaque);
    if (!context) return;
    ++context->counts->use;
    if (self.edict != context->expected_self ||
        !context->runtime->lifecycle().resolve(self))
        ++context->counts->callback_errors;
    if (context->expect_null_other) {
        if (other.edict != nullptr)
            ++context->counts->callback_errors;
    } else if (context->expected_other) {
        if (other.edict != context->expected_other ||
            !context->runtime->lifecycle().resolve(other))
            ++context->counts->callback_errors;
    }

    if (context->remove_other && other.edict) {
        auto removal = other;
        if (!context->runtime->lifecycle().remove_entity(removal) || removal.edict)
            ++context->counts->callback_errors;
    }
    if (context->remove_self) {
        auto removal = self;
        if (!context->runtime->lifecycle().remove_entity(removal) || removal.edict)
            ++context->counts->callback_errors;
    }
}

void entity_touch(abi::EntityHandleE4C85F3 self,
                  abi::EntityHandleE4C85F3 other, void* opaque) noexcept {
    Context* context = context_from(opaque);
    if (!context) return;
    ++context->counts->touch;
    if (self.edict != context->expected_self ||
        !context->runtime->lifecycle().resolve(self))
        ++context->counts->callback_errors;
    if (other.edict != context->expected_other)
        ++context->counts->callback_errors;
    if (context->remove_self) {
        auto removal = self;
        if (!context->runtime->lifecycle().remove_entity(removal) || removal.edict)
            ++context->counts->callback_errors;
    }
}

void entity_blocked(abi::EntityHandleE4C85F3 self,
                    abi::EntityHandleE4C85F3 other, void* opaque) noexcept {
    Context* context = context_from(opaque);
    if (!context) return;
    ++context->counts->blocked;
    if (self.edict != context->expected_self ||
        !context->runtime->lifecycle().resolve(self) ||
        other.edict != context->expected_other)
        ++context->counts->callback_errors;
}

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
} // namespace

int main() {
    abi::XashEngineFunctionsE4C85F3 functions{};
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::SzFromIndex)] =
        generic(&fake_string_from_index);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::RemoveEntity)] =
        generic(&fake_remove_entity);

    Runtime runtime;
    g_runtime = &runtime;
    runtime.bind_engine(&functions);

    Counts counts{};
    Context context{&runtime, &counts};
    const Runtime::ClassDefinition definitions[] = {
        {"test_event_entity", &construct_stub, &spawn_stub, &context,
         &entity_think, &entity_use, &entity_touch, &entity_blocked},
        {"no_event_entity", &construct_stub, &spawn_stub, &context}
    };

    abi::EdictE4C85F3 self{};
    abi::EdictE4C85F3 other{};
    abi::EdictE4C85F3 no_event{};
    self.free = other.free = no_event.free = 0;
    self.serialnumber = 10;
    other.serialnumber = 20;
    no_event.serialnumber = 30;
    self.v.classname = 42;
    other.v.classname = 42;
    no_event.v.classname = 43;

    if (runtime.dispatch_think(&self) !=
            abi::EntityEventDispatchResultE4C85F3::ClassesNotInitialized ||
        runtime.dispatch_use(&self, &other) !=
            abi::EntityEventDispatchResultE4C85F3::ClassesNotInitialized)
        return fail("event dispatch was allowed before class initialization") ? 0 : 1;

    if (runtime.initialize_classes(definitions, 2) !=
        abi::EntityRuntimeClassInitResultE4C85F3::Initialized)
        return fail("event class definitions did not initialize") ? 0 : 1;

    context.expected_self = &self;
    if (runtime.dispatch_think(&self) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        counts.think != 1)
        return fail("Think callback did not dispatch") ? 0 : 1;

    context.expected_other = &other;
    if (runtime.dispatch_use(&self, &other) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        counts.use != 1)
        return fail("Use callback did not receive both entity handles") ? 0 : 1;

    context.expect_null_other = true;
    context.expected_other = nullptr;
    if (runtime.dispatch_use(&self, nullptr) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        counts.use != 2)
        return fail("Use callback did not accept an optional null other entity") ? 0 : 1;
    context.expect_null_other = false;

    context.expected_other = &other;
    if (runtime.dispatch_touch(&self, &other) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        runtime.dispatch_blocked(&self, &other) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        counts.touch != 1 || counts.blocked != 1)
        return fail("Touch or Blocked callback did not dispatch") ? 0 : 1;

    if (runtime.dispatch_think(&no_event) !=
            abi::EntityEventDispatchResultE4C85F3::CallbackNotRegistered ||
        runtime.dispatch_use(&no_event, &self) !=
            abi::EntityEventDispatchResultE4C85F3::CallbackNotRegistered ||
        runtime.dispatch_touch(&no_event, &self) !=
            abi::EntityEventDispatchResultE4C85F3::CallbackNotRegistered ||
        runtime.dispatch_blocked(&no_event, &self) !=
            abi::EntityEventDispatchResultE4C85F3::CallbackNotRegistered)
        return fail("absent optional event callbacks were not rejected explicitly") ? 0 : 1;

    abi::EdictE4C85F3 freed_other{};
    freed_other.free = 1;
    if (runtime.dispatch_use(&self, &freed_other) !=
            abi::EntityEventDispatchResultE4C85F3::InvalidOtherEntity ||
        counts.use != 2)
        return fail("invalid other entity reached Use callback") ? 0 : 1;

    abi::EdictE4C85F3 unknown{};
    unknown.free = 0;
    unknown.serialnumber = 40;
    unknown.v.classname = 99;
    if (runtime.dispatch_think(&unknown) !=
            abi::EntityEventDispatchResultE4C85F3::MissingClassnameService ||
        counts.think != 1)
        return fail("missing classname service did not fail closed") ? 0 : 1;

    auto stale_self = runtime.lifecycle().capture(&self);
    ++self.serialnumber;
    if (runtime.classes().dispatch_think(stale_self, runtime.lifecycle()) !=
            abi::EntityEventDispatchResultE4C85F3::InvalidEntity ||
        counts.think != 1)
        return fail("stale generation handle reached Think callback") ? 0 : 1;
    --self.serialnumber;

    // The pair API also rejects a saved handle for an older other-entity generation.
    const auto current_self = runtime.lifecycle().capture(&self);
    const auto stale_other = runtime.lifecycle().capture(&other);
    ++other.serialnumber;
    if (runtime.classes().dispatch_touch(
            current_self, stale_other, runtime.lifecycle()) !=
        abi::EntityEventDispatchResultE4C85F3::InvalidOtherEntity ||
        counts.touch != 1)
        return fail("stale other-entity generation reached Touch callback") ? 0 : 1;
    --other.serialnumber;

    // A pair callback may synchronously remove the other edict. Dispatch must
    // not dereference it after returning from user code.
    context.expected_self = &self;
    context.expected_other = &other;
    context.remove_other = true;
    if (runtime.dispatch_use(&self, &other) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        other.free == 0 || self.free != 0)
        return fail("Use callback could not safely remove its other entity") ? 0 : 1;
    context.remove_other = false;

    // A callback may also remove the entity whose callback is executing.
    // The dispatch layer must return without inspecting that invalidated edict.
    context.expected_other = &self;
    context.remove_self = true;
    if (runtime.dispatch_touch(&self, &self) !=
            abi::EntityEventDispatchResultE4C85F3::Dispatched ||
        self.free == 0 ||
        runtime.dispatch_think(&self) !=
            abi::EntityEventDispatchResultE4C85F3::InvalidEntity)
        return fail("Touch callback could not safely remove its own entity") ? 0 : 1;

    if (counts.think != 1 || counts.use != 3 || counts.touch != 2 ||
        counts.blocked != 1 || counts.callback_errors != 0)
        return fail("event callback counts, arguments or callback safety checks were incorrect") ? 0 : 1;

    std::cout << "Entity event dispatch passed: Think/Use/Touch/Blocked routing, "
                 "optional callbacks, nullable other handles, invalid/stale entity "
                 "rejection and synchronous self/other removal safety.\n";
    g_runtime = nullptr;
    return 0;
}
