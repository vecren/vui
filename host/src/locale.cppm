export module vui.host:locale;
import rstd;
using namespace rstd::prelude;

export namespace vui::host {
// Linux reads LANGUAGE, then the first nonempty LC_ALL, LC_MESSAGES, or LANG.
// An empty list means no preference is available. Other platforms currently return an empty list.
auto preferred_locales() -> Vec<String>;
}
