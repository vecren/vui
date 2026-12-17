export module vui.debug:protocol;
import :types;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::debug {
struct Parsed {
    String response;
    Option<Command> command;
    String id;
    bool cancel {};
};

class Protocol {
    enum class Mode { New,
                      Negotiated,
                      Legacy,
                      Modern };
    Mode mode_ {};
    bool write_, inspect_;

  public:
    Protocol(bool write = false, bool inspect = false) : write_(write), inspect_(inspect) {}
    auto parse(slice<u8> line) -> Parsed;
    auto complete(ref<str> id, Reply reply) const -> String;
    auto error(ref<str> id, ref<str> reason, ref<str> dispatch) const -> String;
};
}
