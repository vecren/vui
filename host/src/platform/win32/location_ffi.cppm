module;
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <roapi.h>
#include <windows.devices.geolocation.h>

module vui.host:platform.win32.location_ffi;
import :desktop;
import :platform.win32.desktop_ffi;
import rstd;

namespace ffi {
inline constexpr UINT msg_location = WM_APP + 5;

namespace location {
namespace geo = ABI::Windows::Devices::Geolocation;
namespace foundation = ABI::Windows::Foundation;
using Access = foundation::IAsyncOperation<geo::GeolocationAccessStatus>;
using Completion = foundation::IAsyncOperationCompletedHandler<geo::GeolocationAccessStatus>;
using PositionChanged = foundation::ITypedEventHandler<geo::Geolocator *, geo::PositionChangedEventArgs *>;
using StatusChanged = foundation::ITypedEventHandler<geo::Geolocator *, geo::StatusChangedEventArgs *>;
using vui::host::LocationFix;
using vui::host::LocationOptions;
using namespace rstd::prelude;

auto coordinate(geo::IPositionChangedEventArgs *args) -> Option<LocationFix> {
    ShellRef<geo::IGeoposition> position;
    ShellRef<geo::IGeocoordinate> coordinate;
    ShellRef<geo::IGeocoordinateWithPoint> spatial;
    ShellRef<geo::IGeopoint> point;
    geo::BasicGeoposition value {};
    if (FAILED(args->get_Position(&position.ptr)) || FAILED(position.ptr->get_Coordinate(&coordinate.ptr)) ||
        FAILED(coordinate.ptr->QueryInterface(IID_PPV_ARGS(&spatial.ptr))) || FAILED(spatial.ptr->get_Point(&point.ptr)) ||
        FAILED(point.ptr->get_Position(&value)))
        return None();
    LocationFix fix { value.Latitude, value.Longitude };
    double number {};
    if (SUCCEEDED(coordinate.ptr->get_Accuracy(&number)))
        fix.accuracy = Some(number);
    ShellRef<foundation::IReference<double>> altitude, heading, speed;
    if (SUCCEEDED(coordinate.ptr->get_AltitudeAccuracy(&altitude.ptr)) && altitude.ptr)
        fix.altitude = Some(value.Altitude);
    if (SUCCEEDED(coordinate.ptr->get_Heading(&heading.ptr)) && heading.ptr && SUCCEEDED(heading.ptr->get_Value(&number)))
        fix.heading = Some(number);
    if (SUCCEEDED(coordinate.ptr->get_Speed(&speed.ptr)) && speed.ptr && SUCCEEDED(speed.ptr->get_Value(&number)))
        fix.speed = Some(number);
    foundation::DateTime time {};
    constexpr auto unix_epoch = 116444736000000000LL;
    if (SUCCEEDED(coordinate.ptr->get_Timestamp(&time)) && time.UniversalTime >= unix_epoch)
        fix.timestamp_us = Some(vui::Serial((time.UniversalTime - unix_epoch) / 10));
    return Some(rstd::move(fix));
}

enum class State { Waiting,
                   AccessCompleted,
                   Started,
                   Position,
                   Unavailable,
                   Cancelled,
                   Failed };
struct Update {
    State state {};
    LocationFix fix;
};

// WinRT may keep a delegate alive after unsubscription. It never owns or dereferences the window object.
class Observer final : public Completion, public PositionChanged, public StatusChanged, public IAgileObject {
    LONG refs_ { 1 };
    SRWLOCK lock_ = SRWLOCK_INIT;
    HWND window_ {};
    Update next_ {};

    auto publish(Update update) -> HRESULT {
        HWND failed_wake {};
        AcquireSRWLockExclusive(&lock_);
        if (window_ && (next_.state == State::Waiting || next_.state == State::Position)) {
            const bool notify = next_.state == State::Waiting;
            next_ = rstd::move(update);
            if (notify && !PostMessageW(window_, msg_location, 0, 0)) {
                failed_wake = window_;
                next_ = { State::Failed };
            }
        }
        ReleaseSRWLockExclusive(&lock_);
        // A full posted-message queue still accepts a sent notification. It can reenter on the same thread.
        if (failed_wake && !SendNotifyMessageW(failed_wake, msg_location, 0, 0))
            return E_FAIL;
        return S_OK;
    }

  public:
    explicit Observer(HWND window) : window_(window) {}
    static auto operator new(SIZE_T size) noexcept -> void * { return CoTaskMemAlloc(size); }
    static void operator delete(void *ptr) noexcept { CoTaskMemFree(ptr); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        if (id == __uuidof(IUnknown) || id == __uuidof(Completion))
            *out = static_cast<Completion *>(this);
        else if (id == __uuidof(PositionChanged))
            *out = static_cast<PositionChanged *>(this);
        else if (id == __uuidof(StatusChanged))
            *out = static_cast<StatusChanged *>(this);
        else if (id == __uuidof(IAgileObject))
            *out = static_cast<IAgileObject *>(this);
        else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto count = InterlockedDecrement(&refs_);
        if (!count)
            delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Access *, foundation::AsyncStatus status) override {
        if (status == foundation::AsyncStatus::Canceled)
            return publish({ State::Cancelled });
        return publish({ status == foundation::AsyncStatus::Completed ? State::AccessCompleted : State::Unavailable });
    }
    HRESULT STDMETHODCALLTYPE Invoke(geo::IGeolocator *, geo::IStatusChangedEventArgs *args) override {
        geo::PositionStatus status {};
        if (FAILED(args->get_Status(&status)))
            return publish({ State::Failed });
        if (status == geo::PositionStatus_Disabled || status == geo::PositionStatus_NotAvailable)
            return publish({ State::Unavailable });
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Invoke(geo::IGeolocator *, geo::IPositionChangedEventArgs *args) override {
        auto fix = coordinate(args);
        if (!fix)
            return publish({ State::Failed });
        return publish({ State::Position, rstd::move(*fix) });
    }
    auto take() -> Update {
        AcquireSRWLockExclusive(&lock_);
        auto update = rstd::exchange(next_, Update {});
        ReleaseSRWLockExclusive(&lock_);
        return update;
    }
    void detach() {
        AcquireSRWLockExclusive(&lock_);
        window_ = nullptr;
        ReleaseSRWLockExclusive(&lock_);
    }
};

class Session {
    ShellRef<Observer> observer_;
    ShellRef<Access> access_;
    ShellRef<geo::IGeolocator> locator_;
    EventRegistrationToken status_token_ {}, position_token_ {};
    bool initialized_ {}, status_active_ {}, position_active_ {};
    ULONGLONG last_fix_ {};

    auto request(HWND window, HSTRING name) -> State {
        if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED)))
            return State::Unavailable;
        initialized_ = true;
        observer_.ptr = new Observer(window);
        ShellRef<geo::IGeolocatorStatics> factory;
        if (!observer_.ptr || FAILED(RoGetActivationFactory(name, IID_PPV_ARGS(&factory.ptr))) ||
            !IsWindowVisible(window) || GetForegroundWindow() != window ||
            FAILED(factory.ptr->RequestAccessAsync(&access_.ptr)) ||
            FAILED(access_.ptr->put_Completed(observer_.ptr)))
            return State::Unavailable;
        return State::Waiting;
    }
    auto start(HSTRING name, LocationOptions options) -> State {
        geo::GeolocationAccessStatus granted {};
        if (FAILED(access_.ptr->GetResults(&granted)) || granted != geo::GeolocationAccessStatus_Allowed)
            return State::Unavailable;
        access_.reset();
        ShellRef<IInspectable> instance;
        if (FAILED(RoActivateInstance(name, &instance.ptr)) ||
            FAILED(instance.ptr->QueryInterface(IID_PPV_ARGS(&locator_.ptr))))
            return State::Unavailable;
        auto locator = locator_.ptr;
        const auto accuracy = options.accuracy >= 4 ? geo::PositionAccuracy_High : geo::PositionAccuracy_Default;
        if (FAILED(locator->put_DesiredAccuracy(accuracy)) ||
            (options.distance && FAILED(locator->put_MovementThreshold(options.distance))) ||
            (options.seconds && FAILED(locator->put_ReportInterval(options.seconds * 1000))) ||
            FAILED(locator->add_StatusChanged(observer_.ptr, &status_token_)))
            return State::Unavailable;
        status_active_ = true;
        if (FAILED(locator->add_PositionChanged(observer_.ptr, &position_token_)))
            return State::Unavailable;
        position_active_ = true;
        geo::PositionStatus status {};
        if (FAILED(locator->get_LocationStatus(&status)) || status == geo::PositionStatus_Disabled ||
            status == geo::PositionStatus_NotAvailable)
            return State::Unavailable;
        return State::Started;
    }

  public:
    auto poll(HWND window, LocationOptions options) -> Update {
        HSTRING_HEADER header {};
        HSTRING name {};
        constexpr auto &id = RuntimeClass_Windows_Devices_Geolocation_Geolocator;
        if (FAILED(WindowsCreateStringReference(id, ARRAYSIZE(id) - 1, &header, &name)))
            return { State::Failed };
        if (!observer_.ptr)
            return { request(window, name) };
        auto update = observer_.ptr->take();
        if (update.state == State::AccessCompleted)
            return { start(name, options) };
        if (update.state == State::Position) {
            // A movement threshold takes precedence over ReportInterval in WinRT.
            const auto now = GetTickCount64();
            if (last_fix_ && now - last_fix_ < options.seconds * 1000)
                return {};
            last_fix_ = now;
        }
        return update;
    }
    void stop() {
        if (observer_.ptr)
            observer_.ptr->detach();
        if (position_active_)
            locator_.ptr->remove_PositionChanged(position_token_);
        if (status_active_)
            locator_.ptr->remove_StatusChanged(status_token_);
        if (access_.ptr) {
            ShellRef<IAsyncInfo> info;
            if (SUCCEEDED(access_.ptr->QueryInterface(IID_PPV_ARGS(&info.ptr))))
                info.ptr->Cancel();
        }
        locator_.reset();
        access_.reset();
        observer_.reset();
        position_active_ = status_active_ = false;
        last_fix_ = 0;
        if (initialized_)
            RoUninitialize();
        initialized_ = false;
    }
};
} // namespace location
} // namespace ffi
