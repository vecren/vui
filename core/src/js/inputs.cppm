export module vui.js.inputs;

#if LITO_FEAT_JS
import vui.compose;
using namespace rstd::prelude;

export namespace vui::js {
struct [[pmacro::derive("rstd::Clone")]] TextFieldBinding {
    TextEdit model;
    compose::FocusRequester focus;
    bool secure {};
};

struct [[pmacro::derive("rstd::Clone")]] TextFieldProps {
    TextFieldBinding state;
    String label, placeholder;
    bool read_only {};
    Index min_lines, max_lines;
    compose::TextFieldInputOptions input;
    compose::OptionalAction<compose::TextFieldSubmitAction::Signature> submitted;
    compose::OptionalAction<compose::TextFieldEditedAction::Signature> edited;
    compose::Modifier editor_modifier;
};
}
#endif
