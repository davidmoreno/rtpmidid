#pragma once

#include "rtpmidid/poller.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace rtpmididns {
namespace detail {

/// Non-template transport for a queue of tasks that must run on one owner
/// thread (normally the poller thread).
///
/// Producers can call post() from any thread: an eventfd wakes the poller via
/// a registered fd callback, and the tasks are run on the owner thread. When
/// post() is called from the owner thread itself the task runs inline, which
/// avoids a self-deadlock for synchronous callers such as tests.
///
/// Each entry carries a cancel callback so close() can wake/fail requests
/// that are still queued when the queue is shut down.
class eventfd_task_queue_t {
public:
  struct entry_t {
    std::function<void()> run;
    std::function<void(const std::string &)> cancel;
  };

protected:
  eventfd_task_queue_t();
  ~eventfd_task_queue_t();
  eventfd_task_queue_t(const eventfd_task_queue_t &) = delete;
  eventfd_task_queue_t &operator=(const eventfd_task_queue_t &) = delete;

  /// Returns false (and fills reject_reason) if the queue is already closed.
  bool post(entry_t entry, std::string &reject_reason);
  void close(std::string reason);
  bool is_closed() const;
  size_t pending() const;

private:
  void process();
  void drain_eventfd();
  void wake();

  std::thread::id owner_thread_;
  mutable std::mutex mutex_;
  std::deque<entry_t> queue_;
  bool closed_ = false;
  std::string close_reason_;
  int eventfd_ = -1;
  rtpmidid::poller_t::listener_t listener_;
};

} // namespace detail

/// A small thread-safe response queue used to deliver the answer to one
/// request back to the requesting thread. The waiter blocks on a condition
/// variable (not a file descriptor), which is the efficient path for a single
/// thread waiting on its own private queue.
template <typename T> class response_queue_t {
public:
  struct result_t {
    bool ok = false;
    T value{};
    bool timed_out = false;
    bool closed = false;
    std::string error;
  };

  void push(T value) {
    {
      std::lock_guard lock(mutex_);
      if (closed_ || failed_)
        return;
      values_.push_back(std::move(value));
    }
    condition_.notify_all();
  }

  void fail(std::string error) {
    {
      std::lock_guard lock(mutex_);
      if (failed_ || closed_)
        return;
      failed_ = true;
      error_ = std::move(error);
    }
    condition_.notify_all();
  }

  void close(std::string error = "command queue closed") {
    {
      std::lock_guard lock(mutex_);
      if (closed_)
        return;
      closed_ = true;
      if (error_.empty())
        error_ = std::move(error);
    }
    condition_.notify_all();
  }

  result_t
  pop_wait(std::optional<std::chrono::milliseconds> timeout = std::nullopt) {
    std::unique_lock lock(mutex_);
    auto ready = [this] { return !values_.empty() || failed_ || closed_; };
    if (timeout.has_value()) {
      condition_.wait_for(lock, *timeout, ready);
    } else {
      condition_.wait(lock, ready);
    }

    result_t result;
    if (!values_.empty()) {
      result.ok = true;
      result.value = std::move(values_.front());
      values_.pop_front();
      return result;
    }
    if (failed_) {
      result.error = error_.empty() ? "command failed" : error_;
      return result;
    }
    if (closed_) {
      result.closed = true;
      result.error = error_.empty() ? "command queue closed" : error_;
      return result;
    }
    result.timed_out = true;
    return result;
  }

  size_t size() const {
    std::lock_guard lock(mutex_);
    return values_.size();
  }

private:
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<T> values_;
  bool failed_ = false;
  bool closed_ = false;
  std::string error_;
};

/// Templated request/response queue. Requests are executed on the owner
/// (poller) thread; every send() carries its own private response queue so the
/// response cannot be hijacked by another thread.
template <typename Request, typename Response>
class command_queue_t : private detail::eventfd_task_queue_t {
public:
  using consumer_t = std::function<Response(const Request &)>;
  using response_queue_type = response_queue_t<Response>;
  using result_t = typename response_queue_type::result_t;
  using entry_t = typename detail::eventfd_task_queue_t::entry_t;

  explicit command_queue_t(consumer_t consumer)
      : consumer_(std::move(consumer)) {}
  ~command_queue_t() { close("command queue destroyed"); }

  /// Queue a request and return the response queue that will receive its
  /// answer. Called on the owner thread this runs the consumer inline.
  std::shared_ptr<response_queue_type> send(Request request) {
    auto response = std::make_shared<response_queue_type>();
    auto request_ptr = std::make_shared<Request>(std::move(request));
    entry_t entry;
    entry.run = [this, request_ptr, response]() {
      try {
        response->push(consumer_(*request_ptr));
      } catch (const std::exception &e) {
        response->fail(e.what());
      } catch (...) {
        response->fail("unknown exception");
      }
    };
    entry.cancel = [response](const std::string &reason) {
      response->close(reason);
    };

    std::string reject_reason;
    if (!post(std::move(entry), reject_reason))
      response->close(reject_reason);
    return response;
  }

  /// Send a request and block until its response arrives, the queue is closed,
  /// or the timeout expires.
  result_t send_and_wait(Request request,
                         std::optional<std::chrono::milliseconds> timeout =
                             std::chrono::milliseconds{5000}) {
    auto response = send(std::move(request));
    return response->pop_wait(timeout);
  }

  using detail::eventfd_task_queue_t::close;
  using detail::eventfd_task_queue_t::is_closed;
  using detail::eventfd_task_queue_t::pending;

private:
  consumer_t consumer_;
};

} // namespace rtpmididns
