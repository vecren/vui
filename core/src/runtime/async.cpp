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

auto UiSession::poll_local() -> Result<RuntimeTurn, SessionError> {
    if (!deliveries_->local())
        return Err(SessionError { SessionStage::Async, Some(UiError::Routing) });
    if (close_state_ != CloseState::Open)
        return Err(SessionError { SessionStage::Closed });
    if (advancing_ || planning_ || !document_.can_route())
        return Err(SessionError { SessionStage::Reentrant });
    if (!tasks_ || !(*tasks_)->local)
        return Ok(RuntimeTurn {});
    advancing_ = true;
    struct Guard {
        bool &flag;
        ~Guard() { flag = false; }
    } guard { advancing_ };
    auto &tasks = **tasks_;
    auto result = tasks.local->turn();
    if (!result)
        return Err(SessionError { .stage = SessionStage::Async, .async_error = Some(result.unwrap_err().kind()) });
    tasks.turn = result.unwrap();
    return Ok(RuntimeTurn(tasks.turn));
}
} // namespace vui
#endif
