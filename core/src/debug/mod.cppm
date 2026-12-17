export module vui.debug;

#if LITO_FEAT_DEBUG && !defined(__wasm__)
export import :transport;
export import :bridge;
import :query;
import vui;
import rstd;
using namespace rstd::prelude;

export namespace vui::debug {
class Endpoint {
    struct Service;
    Option<Box<Service>> service_;

  public:
    Endpoint();
    Endpoint(const Endpoint &) = delete;
    ~Endpoint();
    auto listen(UiSession &session, Options options) -> Result<empty, String>;
    // True requests another normal advance after an accepted action.
    auto after_advance(const SurfaceInfo &surface) -> bool;
    void completed(FrameIdentity frame);
    void close(bool failed);
};
}
#endif
