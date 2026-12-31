#include "command_queue.hpp"

#include "rtpmidid/exceptions.hpp"
#include "rtpmidid/logger.hpp"
#include "rtpmidid/poller.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/eventfd.h>
#include <unistd.h>

namespace rtpmididns {
namespace detail {

eventfd_task_queue_t::eventfd_task_queue_t()
    : owner_thread_(std::this_thread::get_id()) {
  eventfd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (eventfd_ < 0)
    throw rtpmidid::exception("Could not create command queue eventfd: {}",
                              strerror(errno));
  try {
    listener_ =
        rtpmidid::poller.add_fd_in(eventfd_, [this](int) { this->process(); });
  } catch (...) {
    ::close(eventfd_);
    eventfd_ = -1;
    throw;
  }
}

eventfd_task_queue_t::~eventfd_task_queue_t() {
  close("command queue destroyed");
  // Remove from the poller before closing the fd: removing a closed fd from
  // epoll fails with EBADF and poller_t::__remove_fd throws.
  listener_.stop();
  if (eventfd_ >= 0) {
    ::close(eventfd_);
    eventfd_ = -1;
  }
}

bool eventfd_task_queue_t::post(entry_t entry, std::string &reject_reason) {
  const bool on_owner_thread = std::this_thread::get_id() == owner_thread_;
  {
    std::lock_guard lock(mutex_);
    if (closed_) {
      reject_reason = close_reason_;
      return false;
    }
    if (!on_owner_thread)
      queue_.push_back(std::move(entry));
  }
  if (on_owner_thread) {
    if (entry.run)
      entry.run();
    return true;
  }
  wake();
  return true;
}

void eventfd_task_queue_t::close(std::string reason) {
  std::deque<entry_t> pending_entries;
  std::string close_reason;
  {
    std::lock_guard lock(mutex_);
    if (closed_)
      return;
    closed_ = true;
    close_reason_ = std::move(reason);
    close_reason = close_reason_;
    pending_entries.swap(queue_);
  }
  for (auto &entry : pending_entries) {
    if (entry.cancel)
      entry.cancel(close_reason);
  }
}

bool eventfd_task_queue_t::is_closed() const {
  std::lock_guard lock(mutex_);
  return closed_;
}

size_t eventfd_task_queue_t::pending() const {
  std::lock_guard lock(mutex_);
  return queue_.size();
}

void eventfd_task_queue_t::drain_eventfd() {
  uint64_t value = 0;
  for (;;) {
    auto n = ::read(eventfd_, &value, sizeof(value));
    if (n == sizeof(value))
      continue;
    if (n == -1) {
      if (errno == EINTR)
        continue;
      if (errno != EAGAIN)
        WARNING("Command queue eventfd read failed: {}", strerror(errno));
    }
    return;
  }
}

void eventfd_task_queue_t::wake() {
  const uint64_t one = 1;
  ssize_t written;
  do {
    written = ::write(eventfd_, &one, sizeof(one));
  } while (written == -1 && errno == EINTR);
  if (written == -1 && errno != EAGAIN)
    WARNING("Command queue eventfd write failed: {}", strerror(errno));
}

void eventfd_task_queue_t::process() {
  drain_eventfd();
  for (;;) {
    entry_t entry;
    bool closed = false;
    std::string reason;
    {
      std::lock_guard lock(mutex_);
      if (queue_.empty())
        return;
      entry = std::move(queue_.front());
      queue_.pop_front();
      closed = closed_;
      if (closed)
        reason = close_reason_;
    }
    if (closed) {
      if (entry.cancel)
        entry.cancel(reason);
    } else if (entry.run) {
      entry.run();
    }
  }
}

} // namespace detail
} // namespace rtpmididns
