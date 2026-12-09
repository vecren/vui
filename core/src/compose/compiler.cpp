module vui.compose;
import :compiler;
import :element;
import :runtime;

using namespace rstd::prelude;
using namespace rstd::literals;
using vui::compose::detail::make_composition_rc;

namespace vui::compose::compiler {
auto compose_invocation(CallSite site, rstd::any::TypeId component_type, CompositionContext::Invocation invocation)
    -> Element {
    require(site.id != 0, "compose invocation requires a compiler site"_str, site.source);
    auto *context = current();
    if (context && context->synchronous())
        return context->invoke(identity(site), component_type, site.source, invocation);

    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Component;
    data.get()->identity = Some(identity(site));
    data.get()->component_type = component_type;
    data.get()->source = site.source;
    data.get()->parameters = invocation.parameters(invocation.arguments);
    data.get()->view = invocation.restart(invocation.arguments, data->parameters.clone());
    return Element(rstd::move(data));
}
}
