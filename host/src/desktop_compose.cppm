export module vui.host.desktop_compose;
import vui.host;
import vui.compose;
import rstd;
using namespace rstd::prelude;

export namespace vui::host {
namespace detail {
struct FileChooserBinding {
    compose::Action<DesktopRequest<Vec<String>>(FileChooserOptions)> choose;
    compose::Action<void(FileChooserResult)> result;
    rstd::rc::Weak<compose::ComposeSignal> signal;
    DesktopLease request;
    bool mounted {};
    auto active() const -> bool {
        // Closing the composition precedes effect disposal by up to one update.
        auto owner = signal.upgrade();
        return mounted && owner && !(*owner)->closed;
    }
};
}

class FileChooserLauncher {
    rstd::rc::Weak<detail::FileChooserBinding> binding_;

  public:
    explicit FileChooserLauncher(rstd::rc::Weak<detail::FileChooserBinding> binding) : binding_(rstd::move(binding)) {}

    auto pending() const -> bool {
        auto binding = binding_.upgrade();
        return binding && (*binding)->active() && bool((*binding)->request);
    }
    void cancel() const {
        if (auto binding = binding_.upgrade())
            binding->get()->request.close();
    }

    auto launch(FileChooserOptions options) const -> DesktopResult {
        auto owner = binding_.upgrade();
        if (!owner || !(*owner)->active())
            return Err(DesktopError::Unavailable);
        auto &binding = *owner->get();
        if (binding.request)
            return Err(DesktopError::Busy);
        auto request = binding.choose(rstd::move(options));
        if (!binding.active())
            return Err(DesktopError::Unavailable);
        // A synchronous error may start another request from the callback.
        if (auto ready = request.take_result()) {
            binding.result(rstd::move(*ready));
        } else {
            binding.request = rstd::move(request).then([weak = binding_](FileChooserResult result) {
                if (auto current = weak.upgrade(); current && (*current)->active()) {
                    current->get()->request.close();
                    (*current)->result(rstd::move(result));
                }
            });
        }
        return Ok(empty {});
    }
};

template <rstd::Impled<FileChooser> Source>
[[vui::compose]]
auto remember_file_chooser(Source source, compose::Key key, compose::Action<void(FileChooserResult)> on_result)
    -> FileChooserLauncher {
    auto group = compose::group(rstd::move(key));
    auto current = compose::remember_action(rstd::move(on_result));
    compose::EffectKeys inputs { compose::StableValue { source } };
    auto signal = compose::compiler::context()->signal();
    auto binding = compose::remember(inputs, [source, current, signal] {
        return rstd::rc::make_rc<detail::FileChooserBinding>(detail::FileChooserBinding {
            [source](FileChooserOptions options) mutable {
                return rstd::as<FileChooser>(source).choose_files(rstd::move(options));
            },
            current,
            signal });
    });
    compose::effect(inputs, [binding]() mutable {
        binding.get()->mounted = true;
        return compose::EffectLease([binding]() mutable {
            binding.get()->mounted = false;
            binding.get()->request.close();
        });
    });
    return FileChooserLauncher(binding.downgrade());
}
} // namespace vui::host
