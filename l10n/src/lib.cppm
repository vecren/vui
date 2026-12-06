export module vui.l10n;
export import rstd;

using namespace rstd::prelude;

export namespace vui::l10n {
struct LocaleSelection {
    usize index;
    bool right_to_left {};
};

// The first supported tag is the default. Unrelated languages and scripts do not match.
auto resolve_locale(slice<ref<str>> supported, slice<String> preferred) -> LocaleSelection;
auto message_locale_index(slice<ref<str>> supported, ref<str> requested) -> usize;
auto canonical_locale(ref<str> tag) -> Result<String, String>;

enum class ArgumentKind { Any,
                          Integer,
                          Text };
struct MessageParameter {
    String name;
    ArgumentKind kind;
};
struct MessageArgument {
    ref<str> name;
    Option<i64> integer;
    ref<str> text;
};

auto inspect_message(ref<str> pattern) -> Result<Vec<MessageParameter>, String>;
auto format_message(ref<str> locale, ref<str> pattern, slice<MessageArgument> arguments = {},
                    const rstd::alloc::SharedAllocator &scratch = {}) -> Result<String, String>;
}
