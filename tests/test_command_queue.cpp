#include "../src/command_queue.hpp"
#include "../tests/test_case.hpp"
#include "test_utils.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {
template <typename Queue>
void wait_for_pending(const Queue &queue, size_t expected = 1) {
  auto deadline = std::chrono::steady_clock::now() + 1000ms;
  while (queue.pending() < expected &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(1ms);
}
} // namespace

void test_response_queue_basics() {
  rtpmididns::response_queue_t<int> queue;
  ASSERT_EQUAL(queue.size(), 0u);

  queue.push(1);
  queue.push(2);
  ASSERT_EQUAL(queue.size(), 2u);
  auto first = queue.pop_wait(10ms);
  ASSERT_TRUE(first.ok);
  ASSERT_EQUAL(first.value, 1);
  auto second = queue.pop_wait(10ms);
  ASSERT_TRUE(second.ok);
  ASSERT_EQUAL(second.value, 2);

  auto timeout = queue.pop_wait(10ms);
  ASSERT_FALSE(timeout.ok);
  ASSERT_TRUE(timeout.timed_out);
  ASSERT_FALSE(timeout.closed);

  queue.fail("boom");
  auto failed = queue.pop_wait(10ms);
  ASSERT_FALSE(failed.ok);
  ASSERT_FALSE(failed.timed_out);
  ASSERT_FALSE(failed.closed);
  ASSERT_TRUE(failed.error == "boom");
}

void test_response_queue_close() {
  rtpmididns::response_queue_t<int> queue;
  queue.close("shut down");
  auto result = queue.pop_wait(10ms);
  ASSERT_FALSE(result.ok);
  ASSERT_TRUE(result.closed);
  ASSERT_FALSE(result.timed_out);
  ASSERT_TRUE(result.error == "shut down");
}

/// The producer writes to the eventfd from another thread; the poller must
/// wake from epoll_wait immediately instead of waiting for its timeout, and the
/// consumer must execute on the owner (poller) thread.
void test_queue_wakes_poller_and_runs_on_owner_thread() {
  const auto owner = std::this_thread::get_id();
  bool ran = false;
  std::thread::id ran_on;
  rtpmididns::command_queue_t<std::string, int> queue(
      [&](const std::string &request) {
        ran = true;
        ran_on = std::this_thread::get_id();
        return static_cast<int>(request.size());
      });

  std::atomic<bool> done{false};
  int response_value = -1;
  auto start = std::chrono::steady_clock::now();
  std::thread producer([&] {
    std::this_thread::sleep_for(20ms);
    auto response = queue.send(std::string("hello"));
    auto result = response->pop_wait(1000ms);
    response_value = result.ok ? result.value : -1;
    done = true;
  });

  poller_wait_until([&] { return done.load(); }, 1000ms);
  auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  producer.join();

  ASSERT_TRUE(done.load());
  ASSERT_EQUAL(response_value, 5);
  ASSERT_TRUE(ran);
  ASSERT_TRUE(ran_on == owner);
  ASSERT_LT(elapsed.count(), 500);
}

/// Requests sent from another thread are all executed on the owner thread in
/// FIFO order, and each answers its own response queue.
void test_queue_processes_commands_in_order() {
  const auto owner = std::this_thread::get_id();
  std::vector<int> processed;
  std::vector<std::thread::id> processed_on;
  rtpmididns::command_queue_t<int, int> queue([&](const int &request) {
    processed.push_back(request);
    processed_on.push_back(std::this_thread::get_id());
    return request * 2;
  });

  std::vector<std::shared_ptr<rtpmididns::response_queue_t<int>>> responses;
  std::thread producer([&] {
    for (int i = 0; i < 20; i++)
      responses.push_back(queue.send(i));
  });
  producer.join();

  ASSERT_EQUAL(queue.pending(), 20u);
  poller_wait_until([&] { return queue.pending() == 0; }, 1000ms);

  ASSERT_EQUAL(processed.size(), 20u);
  ASSERT_EQUAL(responses.size(), 20u);
  for (int i = 0; i < 20; i++) {
    ASSERT_EQUAL(processed[static_cast<size_t>(i)], i);
    ASSERT_TRUE(processed_on[static_cast<size_t>(i)] == owner);
    auto result = responses[static_cast<size_t>(i)]->pop_wait(10ms);
    ASSERT_TRUE(result.ok);
    ASSERT_EQUAL(result.value, i * 2);
  }
}

void test_owner_thread_executes_inline() {
  const auto owner = std::this_thread::get_id();
  bool ran = false;
  std::thread::id ran_on;
  rtpmididns::command_queue_t<std::string, std::string> queue(
      [&](const std::string &request) {
        ran = true;
        ran_on = std::this_thread::get_id();
        return request + "!";
      });

  auto result = queue.send_and_wait(std::string("hi"));
  ASSERT_TRUE(result.ok);
  ASSERT_TRUE(result.value == "hi!");
  ASSERT_TRUE(ran);
  ASSERT_TRUE(ran_on == owner);
  ASSERT_EQUAL(queue.pending(), 0u);
}

void test_close_fails_pending_and_rejects_new() {
  rtpmididns::command_queue_t<int, int> queue(
      [](const int &request) { return request; });

  std::atomic<bool> done{false};
  rtpmididns::response_queue_t<int>::result_t pending_result;
  std::thread producer([&] {
    pending_result = queue.send_and_wait(1, 2000ms);
    done = true;
  });

  wait_for_pending(queue);
  ASSERT_EQUAL(queue.pending(), 1u);
  queue.close("closing");
  producer.join();
  ASSERT_TRUE(done.load());
  ASSERT_FALSE(pending_result.ok);
  ASSERT_TRUE(pending_result.closed);
  ASSERT_TRUE(pending_result.error == "closing");

  auto rejected = queue.send_and_wait(2, 10ms);
  ASSERT_FALSE(rejected.ok);
  ASSERT_TRUE(rejected.closed);
  ASSERT_TRUE(queue.is_closed());
  ASSERT_EQUAL(queue.pending(), 0u);
}

void test_timeout_returns_and_late_response_is_delivered() {
  rtpmididns::command_queue_t<int, int> queue(
      [](const int &request) { return request + 1; });

  std::shared_ptr<rtpmididns::response_queue_t<int>> response;
  rtpmididns::response_queue_t<int>::result_t timed_out;
  std::thread producer([&] {
    response = queue.send(10);
    timed_out = response->pop_wait(20ms);
  });
  producer.join();

  ASSERT_TRUE(timed_out.timed_out);
  ASSERT_FALSE(timed_out.ok);
  ASSERT_EQUAL(queue.pending(), 1u);

  poller_wait_until([&] { return queue.pending() == 0; }, 1000ms);
  auto late = response->pop_wait(10ms);
  ASSERT_TRUE(late.ok);
  ASSERT_EQUAL(late.value, 11);
}

void test_consumer_exception_is_reported() {
  rtpmididns::command_queue_t<int, int> queue([](const int &request) -> int {
    if (request == 1)
      throw std::runtime_error("bad request");
    return request;
  });

  rtpmididns::response_queue_t<int>::result_t result;
  std::thread producer([&] { result = queue.send_and_wait(1, 1000ms); });
  wait_for_pending(queue);
  ASSERT_EQUAL(queue.pending(), 1u);
  poller_wait_until([&] { return queue.pending() == 0; }, 1000ms);
  producer.join();

  ASSERT_FALSE(result.ok);
  ASSERT_FALSE(result.timed_out);
  ASSERT_FALSE(result.closed);
  ASSERT_TRUE(result.error == "bad request");
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_response_queue_basics),
      TEST(test_response_queue_close),
      TEST(test_queue_wakes_poller_and_runs_on_owner_thread),
      TEST(test_queue_processes_commands_in_order),
      TEST(test_owner_thread_executes_inline),
      TEST(test_close_fails_pending_and_rejects_new),
      TEST(test_timeout_returns_and_late_response_is_delivered),
      TEST(test_consumer_exception_is_reported),
  };
  return tests.run(argc, argv) ? 0 : 1;
}
