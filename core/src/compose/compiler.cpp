module vui.compose;
import :compiler;
import :element;
import :runtime;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;
using vui::compose::detail::make_composition_rc;

namespace vui::compose::compiler {
auto make_restart_view(Rc<ComponentParameters> parameters, Element (*replay)(const ComponentParameters &))
    -> Rc<ViewFunction> {
    return make_composition_rc<ViewFunction>(
        [parameters = rstd::move(parameters), replay](CompositionContext &) {
            return replay(*parameters.get());
        });
}

auto make_restart_view(Rc<ComponentParameters> parameters, void (*replay)(const ComponentParameters &))
    -> Rc<ViewFunction> {
    return make_composition_rc<ViewFunction>(
        ViewFunction::Observer {},
        [parameters = rstd::move(parameters), replay](CompositionContext &) {
            replay(*parameters.get());
        });
}

static auto component(CallSite site, rstd::any::TypeId component_type) -> Rc<ElementData> {
    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Component;
    data.get()->identity = Some(identity(site));
    data.get()->component_type = component_type;
    data.get()->source = site.source;
    return data;
}

void compose_observer(CallSite site, rstd::any::TypeId component_type, Rc<ComponentParameters> parameters,
                      Rc<ViewFunction> view) {
    auto *owner = context(site);
    auto data = component(site, component_type);
    data.get()->parameters = rstd::move(parameters);
    data.get()->view = rstd::move(view);
    owner->observe(Element(rstd::move(data)));
}

auto compose_invocation(CallSite site, rstd::any::TypeId component_type, CompositionContext::Invocation invocation)
    -> Element {
    require(site.id != 0, "compose invocation requires a compiler site"_str, site.source);
    auto *context = current();
    if (context && context->synchronous())
        return context->invoke(identity(site), component_type, site.source, invocation);

    auto data = component(site, component_type);
    data.get()->parameters = invocation.parameters(invocation.arguments);
    data.get()->view = invocation.restart(invocation.arguments, data->parameters.clone());
    return Element(rstd::move(data));
}
}
