export module vui.js:hooks;
import :engine;
import :layout;
import :scroll;
import :editor;
import :media;
import :l10n;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::js::detail {
namespace {
auto state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.len() == usize(1) || args.len() == usize(2), "state expects an initial value"_str);
    auto &scope = *cx::compiler::context();
    auto slot = args.len() == usize(1) ? scope.slot(Serial(1)) : scope.slot(vm.key(args[usize()]));
    auto handle = cx::require(scope.state(slot, Stored { vm.pin(args[args.len() - usize(1)]) }));
    auto object = cx::require(scope.remember<Root>(rstd::move(slot), [&]() -> cx::ComposeResult<Root> {
        auto access = host(vm, "value"_str, 0, [handle](Engine &engine, slice<Value> args) {
            auto *active = cx::compiler::current();
            if (args.is_empty()) {
                auto read = cx::require(active ? active->read(handle.value()) : handle.committed());
                return read.value().root.value();
            }
            cx::require(!active, "cannot write state while composing"_str);
            cx::require(handle.set(Stored { engine.pin(args[usize()]) }));
            return Value {};
        });
        auto &heap = vm.runtime.heap();
        auto created = heap.make_object();
        cx::require(created.is_ok(), "cannot create state handle"_str);
        auto state = created.unwrap();
        cx::require(heap.define_accessor_property(state.value().as_Object().id,
                                                  { name("value"_str), access.value(), access.value(), true, false })
                        .unwrap_or(false),
                    "cannot bind state accessors"_str);
        return Ok(rstd::move(state));
    }));
    return cx::require(object.get())->value();
}

struct Dependencies {
    Rc<Vec<Root>> values;
    auto operator==(const Dependencies &other) const -> bool {
        if (values->len() != other.values->len())
            return false;
        for (usize i {}; i < values->len(); ++i)
            if (!vecjs::same_value((*values)[i].value(), (*other.values)[i].value()))
                return false;
        return true;
    }
};

auto dependencies(Engine &vm, slice<Value> args) -> cx::EffectKeys {
    cx::require(args.len() == usize(2) && vm.callable(args[usize(1)]),
                "expected dependencies and a function"_str);
    auto count = vm.length(args[usize()]);
    cx::require(count <= 4096, "too many dependencies"_str);
    auto values = rstd::rc::make_rc<Vec<Root>>();
    for (Index i {}; i < count; ++i)
        values.get()->push(vm.pin(vm.at(args[usize()], i)));
    return cx::EffectKeys { cx::StableValue<Dependencies> { { rstd::move(values) } } };
}

auto remember(Engine &vm, slice<Value> args) -> Value {
    auto &scope = *cx::compiler::context();
    auto saved = cx::require(scope.remember<Root>(scope.slot(Serial(2)), dependencies(vm, args), [&]() -> cx::ComposeResult<Root> {
        return Ok(vm.call(args[usize(1)], {}));
    }));
    return cx::require(saved.get())->value();
}

auto effect(Engine &vm, slice<Value> args) -> Value {
    auto &scope = *cx::compiler::context();
    auto keys = dependencies(vm, args);
    cx::require(scope.effect(scope.slot(Serial(3)), rstd::move(keys), [owner = vm.weak.upgrade().unwrap(), start = vm.pin(args[usize(1)])](cx::CommittedContext &) mutable -> cx::ComposeResult<cx::EffectLease> {
        try {
            auto stop = owner.get()->call(start.value(), {});
            if (stop.value().is_Undefined())
                return Ok(cx::EffectLease {});
            cx::require(owner.get()->callable(stop.value()), "effect must return a cleanup function or undefined"_str);
            return Ok(cx::EffectLease([owner = owner.clone(), stop = rstd::move(stop)]() mutable {
                if (owner->closed)
                    return;
                try {
                    owner.get()->call(stop.value(), {});
                } catch (cx::ComposeError &failure) {
                    owner.get()->cleanup_error = rstd::move(failure.operation);
                }
            }));
        } catch (cx::ComposeError &failure) {
            return Err(rstd::move(failure));
        }
    }));
    return {};
}

auto create_local(Engine &vm, slice<Value>) -> Value {
    cx::require(!cx::compiler::current(), "createLocal must be called outside composition"_str);
    auto index = vm.locals.len();
    vm.locals.push(cx::CompositionLocal<Option<Stored>>(None<Stored>()));
    return Value::Number(double(index.to_primitive()));
}

auto read_local(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.len() == usize(2), "invalid local read"_str);
    auto value = cx::require(cx::compiler::context()->read(vm.local(args[usize()])));
    auto bound = value.value();
    return bound ? bound->root.value() : args[usize(1)];
}
}
}

export namespace vui::js::detail {
auto hooks(Engine &vm) -> Vec<vecjs::HostModuleExport> {
    Vec<vecjs::HostModuleExport> exports;
    auto add = [&](ref<str> label, unsigned length, auto fn) {
        exports.push({ name(label), host(vm, label, length, fn) });
    };
    add("state"_str, 1, state);
    add("createNodeRef"_str, 0, create_node_ref);
    add("createLazyState"_str, 0, create_lazy_state);
    add("createScrollState"_str, 0, create_scroll_state);
    add("createTextFieldState"_str, 0, create_text_field_state);
    add("createSvg"_str, 1, create_svg);
    add("createImage"_str, 3, create_image);
    add("svgAvailable"_str, 0, svg_available);
    add("remember"_str, 2, remember);
    add("effect"_str, 2, effect);
    add("create"_str, 0, create_local);
    add("read"_str, 2, read_local);
    add("useLocale"_str, 0, use_locale);
    return exports;
}
}
