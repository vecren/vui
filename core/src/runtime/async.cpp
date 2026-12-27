module vui;
import :runtime.async;
import :runtime.session;
import :runtime.delivery;
import :runtime.wakeup;
import rstd;
#if !__is_target_os(unknown)
using namespace rstd::prelude;
using rstd::async::AnyExecutor;
using rstd::async::ExecutorJob;
using rstd::async::Runtime;
using rstd::async::RuntimeBuilder;
using rstd::async::RuntimeTurn;

namespace vui {
namespace {
struct LocalDrive {
    bool &flag;
    explicit LocalDrive(bool &flag) : flag(flag) { flag = true; }
    ~LocalDrive() { flag = false; }
};

struct UiExecutor {
    UiSender<ExecutorJob> sender;

    auto post_job(ExecutorJob job) const -> bool {
        auto sent = sender.try_send(rstd::move(job));
        if (!sent)
            return false;
        if (sent->wake == Some(FrameWakeResult::Failed))
            sender.request_wake();
        return true;
    }

    auto is_closed() const -> bool { return !sender.current(); }
};
}

auto UiSession::ui_executor() -> Result<AnyExecutor, UiError> {
    if (!deliveries_->local())
        return Err(UiError::Routing);
    if (close_state_ != CloseState::Open)
        return Err(UiError::Cancelled);
    if (!tasks_)
        tasks_ = Some(Box<detail::UiTasks>::make());
    auto &endpoint = (*tasks_)->receiver;
    if (!endpoint) {
        auto opened = receiver<ExecutorJob>([](ExecutorJob job) {
            job.run();
        });
        if (!opened)
            return Err(opened.unwrap_err());
        endpoint = Some(opened.unwrap());
    }
    return Ok(AnyExecutor::from_executor(UiExecutor { endpoint->sender() }));
}

auto UiSession::task_runtime(bool local) -> Result<Runtime *, UiError> {
    if (!deliveries_->local())
        return Err(UiError::Routing);
    if (close_state_ != CloseState::Open)
        return Err(UiError::Cancelled);
    if (!tasks_)
        tasks_ = Some(Box<detail::UiTasks>::make());
    auto &slot = local ? (*tasks_)->local : (*tasks_)->background;
    if (!slot) {
        auto builder = local ? RuntimeBuilder::current_thread() : RuntimeBuilder::multi_thread();
        auto runtime = builder.enable_all().build();
        if (!runtime)
            return Err(UiError::Limit);
        slot = Some(runtime.unwrap());
    }
    if (local)
        (*tasks_)->turn.immediate = true;
    return Ok(&*slot);
}

auto UiSession::check_local_drive() -> Result<empty, SessionError> {
    if (!deliveries_->local())
        return Err(SessionError { SessionStage::Async, Some(UiError::Routing) });
    if (close_state_ != CloseState::Open)
        return Err(SessionError { SessionStage::Closed });
    if (advancing_ || planning_ || !document_.can_route())
        return Err(SessionError { SessionStage::Reentrant });
    return Ok(empty {});
}

auto UiSession::local_waker() -> Option<FrameWaker> {
    if (!deliveries_->local() || close_state_ != CloseState::Open || !tasks_ || !(*tasks_)->local)
        return None();
    auto &tasks = **tasks_;
    if (!tasks.interrupt)
        tasks.interrupt = Some(FrameWaker::make([handle = tasks.local->handle()] {
            return handle.unpark() ? FrameWakeResult::Queued : FrameWakeResult::Closed;
        }));
    return Some(FrameWaker(*tasks.interrupt));
}

auto UiSession::park_local(rstd::time::Duration limit) -> Result<empty, SessionError> {
    auto checked = check_local_drive();
    if (!checked)
        return checked;
    if (!tasks_ || !(*tasks_)->local || (*tasks_)->turn.immediate)
        return Ok(empty {});
    LocalDrive drive(advancing_);
    auto parked = (*tasks_)->local->park_for(limit);
    if (!parked)
        return Err(SessionError { .stage = SessionStage::Async, .async_error = Some(parked.unwrap_err().kind()) });
    (*tasks_)->turn.immediate = true;
    return Ok(empty {});
}

auto UiSession::poll_local() -> Result<RuntimeTurn, SessionError> {
    auto checked = check_local_drive();
    if (!checked)
        return Err(checked.unwrap_err());
    if (!tasks_ || !(*tasks_)->local)
        return Ok(RuntimeTurn {});
    LocalDrive drive(advancing_);
    auto &tasks = **tasks_;
    auto result = tasks.local->turn();
    if (!result)
        return Err(SessionError { .stage = SessionStage::Async, .async_error = Some(result.unwrap_err().kind()) });
    tasks.turn = result.unwrap();
    return Ok(RuntimeTurn(tasks.turn));
}
} // namespace vui
#endif
