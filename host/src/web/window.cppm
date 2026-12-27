module;
#include <rstd/macro.hpp>
export module vui.host:web.window;
import :session;
import vui.render;
import vui.compose;
import wasmto;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace wasmto::web;
using wasmto::JsError;

namespace vui::host {
auto failure(ref<str> message) -> JsError { return JsError(wasmto::JsValue::error(message)); }
}

export namespace vui::host {
inline void install_clock() {
    rstd::time::set_monotonic_clock([]() noexcept {
        return rstd::time::Duration::from_nanos(u64(rstd::uint64_t(wasmto::performance_now() * 1e6)));
    });
}

class Window {
    struct Submitted {
        UiFrame frame;
        vrento::webgpu::Submission ticket;
    };
    UiSession session_;
    Option<compose::Composition> composition_;
    Option<gpu::Renderer> renderer_;
    Vec<Submitted> submitted_;
    Vec<InputEvent> events_;
    SurfaceInfo surface_;

  public:
    Window() = default;
    explicit Window(MutationReporting reporting) : session_(reporting) {}
    Window(const Window &) = delete;
    auto operator=(const Window &) -> Window & = delete;

    auto session() -> UiSession & { return session_; }
    auto ready() const -> bool { return renderer_ && renderer_->ready(); }
    auto draw_stats() const -> Option<gpu::DrawStats> {
        return renderer_ ? renderer_->draw_stats() : None<gpu::DrawStats>();
    }
    auto size() const -> Size { return surface_.logical_size; }

    auto resize(Size size) -> Result<empty, JsError> {
        if (!size.valid() || size.width == 0 || size.height == 0)
            return Err(failure("Invalid Vui logical extent"_str));
        if (surface_.logical_size != size) {
            surface_.logical_size = size;
            surface_.pixel_size = None();
        }
        return Ok(empty {});
    }

    auto open(GPU webgpu, GPUDevice device, GPUCanvasContext context, Size size, usize capacity = usize(1))
        -> Result<empty, JsError> {
        if (renderer_ || composition_)
            return Err(failure("Invalid Vui window"_str));
        rstd_try(resize(size));
        auto installed = install_system_text(session_.document());
        if (!installed)
            return Err(failure(installed.unwrap_err() == UiError::TextServiceMissing
                                   ? "Could not open browser fonts"_str
                                   : "Could not install Vui text service"_str));
        renderer_ = Some(rstd_try(gpu::Renderer::create(rstd::move(webgpu), rstd::move(device), rstd::move(context), capacity)));
        return Ok(empty {});
    }

    auto mount(GPU webgpu, GPUDevice device, GPUCanvasContext context, Size size,
               compose::Element content) -> Result<empty, JsError> {
        rstd_try(open(rstd::move(webgpu), rstd::move(device), rstd::move(context), size));
        auto &ui = session_.document();
        auto root = ui.create<Stack>(NodeStyleBuilder {}.width(size.width).height(size.height).build());
        if (!root || ui.mount(*root).is_err())
            return Err(failure("Could not mount the Vui root"_str));
        auto composition = compose::Composition::create(session_, *root);
        if (!composition || composition->set_content(rstd::move(content)).is_err())
            return Err(failure("Could not mount Compose content"_str));
        composition_ = Some(rstd::move(composition).unwrap());
        return Ok(empty {});
    }

    void post(InputEvent event) {
        event.sample_time = { 1, Serial(wasmto::performance_now() * 1e6) };
        events_.push(rstd::move(event));
    }

    void text(ref<str> value, bool composing) {
        const auto request = session_.input().text_input_request();
        if (!request)
            return;
        auto text = TextInput::create(value);
        if (text)
            post({ .type = composing ? EventType::TextEditing : EventType::TextInput,
                   .text = rstd::move(text).unwrap(),
                   .text_session = request->session });
    }

    auto selected_text() -> String {
        const auto state = session_.input().text_input_state();
        if (!state || state->request.secure || !state->surrounding.present())
            return {};
        const auto &selection = state->surrounding;
        auto start = rstd::cmp::min(selection.anchor, selection.cursor);
        auto end = rstd::cmp::max(selection.anchor, selection.cursor);
        return String::make(selection.text.text()->get(usize(start), usize(end)).unwrap());
    }

    void pointer(EventType type, Index id, PointerKind kind, Point normalized) {
        const auto size = surface_.logical_size;
        post({ .type = type, .pointer = id, .position = { normalized.x * size.width, normalized.y * size.height }, .button = type == EventType::PointerDown || type == EventType::PointerUp ? PointerButton::Primary : PointerButton::None, .pointer_kind = kind });
    }

    template <class Check>
    auto draw(PixelSize pixels, Check after_advance, Option<Serial> sample_ns = {}) -> Result<bool, JsError> {
        if (!ready() || !pixels.width || !pixels.height)
            return Err(failure("Window is closed, busy or has zero extent"_str));
        if (!surface_.pixel_size || *surface_.pixel_size != pixels) {
            surface_.scale = pixels.width / surface_.logical_size.width;
            surface_.pixel_size = Some(pixels);
            ++surface_.generation;
        }
        const FrameTiming timing { .now_ns = Serial(wasmto::performance_now() * 1e6), .sample_ns = sample_ns };
        auto advanced = session_.advance(events_.as_slice(), timing, surface_);
        events_.clear();
        if (!advanced)
            return Err(failure(rstd::format("Vui advance failed at stage {}", unsigned(advanced.unwrap_err().stage)).as_str()));
        if (composition_)
            if (auto report = composition_->last_result(); report && report->is_err())
                return Err(failure(rstd::format("Compose failed at stage {}", unsigned(report->unwrap_err().stage)).as_str()));
        rstd_try(after_advance());
        if (auto mutation = detail::poll_failed_mutation(session_))
            return Err(failure(rstd::format("Vui mutation {} failed with error {}", mutation->id, unsigned(*mutation->error)).as_str()));
        auto frame = session_.plan_ui_frame(gpu::frame_clip_culling);
        if (!frame)
            return Err(failure(rstd::format("Vui frame planning failed with {}", unsigned(frame.unwrap_err())).as_str()));
        auto ticket = rstd_try(renderer_->draw(frame->plan()));
        submitted_.push({ rstd::move(frame).unwrap(), rstd::move(ticket) });
        return Ok(advanced->animations_active || advanced->state_pending || session_.continuous_advance());
    }

    auto draw(PixelSize pixels) -> Result<bool, JsError> {
        return draw(pixels, []() -> Result<empty, JsError> {
            return Ok(empty {});
        });
    }

    // Observe each new submission and acknowledge the oldest in queue order.
    auto completion() const -> Result<wasmto::Promise<empty>, JsError> {
        if (submitted_.is_empty())
            return Err(failure("No submitted Vui frame"_str));
        return Ok(submitted_[submitted_.len() - usize(1)].ticket.completion());
    }

    auto take_resident_image_results() -> Vec<ImageResidentResult> {
        return renderer_ ? renderer_->take_resident_image_results() : Vec<ImageResidentResult> {};
    }

    auto complete(Vec<ImageResidentResult> *feedback = nullptr) -> Result<bool, JsError> {
        if (submitted_.is_empty())
            return Err(failure("No submitted Vui frame"_str));
        rstd_try(renderer_->complete(submitted_[usize {}].ticket, feedback));
        auto done = session_.complete_frame(submitted_.remove(usize {}).frame);
        if (!done)
            return Err(failure("Could not acknowledge the Vui frame"_str));
        return Ok(*done);
    }

    auto close(bool lost) -> Result<bool, JsError> {
        if (!submitted_.is_empty() && !lost)
            return Err(failure("Vui frame is still pending"_str));
        submitted_.clear();
        composition_ = None();
        auto closed = session_.close();
        if (renderer_) {
            auto renderer = renderer_.take().unwrap();
            rstd_try(renderer.close(lost));
        }
        if (!closed)
            return Err(failure("Could not close the Vui session"_str));
        return Ok(true);
    }
};
}
