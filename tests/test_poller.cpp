/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "./test_case.hpp"
#include "./test_utils.hpp"
#include <chrono>
#include <functional>
#include <memory>
#include <ratio>
#include <rtpmidid/poller.hpp>
#include <vector>
using namespace std::chrono_literals;

/// To check for bug https://github.com/davidmoreno/rtpmidid/issues/39
void test_timer_event_order() {
  int state = 0;
  auto t1 = rtpmidid::poller.add_timer_event(10ms, [&state] {
    DEBUG("1st Poller {}", state);
    ASSERT_EQUAL(state, 0);
    state = 1;
  });
  auto t2 = rtpmidid::poller.add_timer_event(20ms, [&state] {
    DEBUG("2nd Poller {}", state);
    ASSERT_EQUAL(state, 1);
    state = 2;
  });
  {
    auto t3 = rtpmidid::poller.add_timer_event(5ms, [] {
      FAIL("Should never be called. RTTI should have removed it");
    });
  }

  while (state != 2) {
    rtpmidid::poller.wait();
  }
}

int32_t to_ms(std::chrono::milliseconds ms) { return ms.count(); }

template <typename T> int32_t to_ms(T mc) {
  return to_ms(std::chrono::duration_cast<std::chrono::milliseconds>(mc));
}
void test_wait_ms() {
  for (auto ms : {10, 20, 50, 200, 500}) {
    auto start = std::chrono::steady_clock::now();
    auto pre = std::chrono::steady_clock::now() - start;
    bool called = false;
    auto timer = rtpmidid::poller.add_timer_event(
        std::chrono::milliseconds(ms), [&start, &pre, &ms, &called] {
          auto post = std::chrono::steady_clock::now() - start;
          DEBUG("TIMER W {} - {} = {}", to_ms(pre), to_ms(post),
                to_ms(post - pre));

          ASSERT_GTE(to_ms(post - pre), ms);
          called = true;
        });

    auto post = pre;

    // do active waiting
    while (true) {
      DEBUG("Wait");
      rtpmidid::poller.wait(2000ms);
      post = std::chrono::steady_clock::now() - start;
      DEBUG("{} ms passed since last wait", to_ms(post - pre));
      if (to_ms(post - pre) >= ms)
        break;
    }
    DEBUG("POLLER W {} - {} = {}", to_ms(pre), to_ms(post), to_ms(post - pre));
    ASSERT_LT(to_ms(post - pre), 1000);

    ASSERT_GTE(to_ms(post - pre), ms);
    ASSERT_TRUE(called);
  }
}

/// The closure of a timer callback must still be alive while it runs. The
/// poller used to call the std::function stored in the entry in place, so a
/// callback that cancelled its own timer (or re-armed it, or destroyed its
/// owner) erased the entry and destroyed the closure that was still executing.
/// `alive` is a weak reference to a token only the closure owns, so the
/// destruction is observable without a sanitizer.
void test_timer_callback_cancels_itself() {
  auto timer = std::make_unique<rtpmidid::poller_t::timer_t>();
  auto token = std::make_shared<int>(0);
  std::weak_ptr<int> alive = token;
  int calls = 0;
  *timer = rtpmidid::poller.add_timer_event(
      10ms, [&timer, &calls, &alive, token = std::move(token)] {
        calls++;
        timer->disable();
        ASSERT_FALSE(alive.expired());
      });

  poller_wait_for(100ms);
  ASSERT_EQUAL(calls, 1);
  ASSERT_EQUAL(timer->id, 0);
  ASSERT_TRUE(alive.expired());
}

/// A callback that re-arms itself and adds enough timers to reallocate the
/// timer vector it is stored in. This is what the journal timer (re-arms on
/// every 100 ms tick) and the server peer timers (a timer firing reaps a peer
/// and re-arms the rest) do on every tick. The first tick owns a token that
/// the re-armed ticks do not, so the token dies exactly when the first closure
/// is destroyed: ran in place, that is before the callback returns.
void test_timer_callback_rearms_and_adds_timers() {
  int calls = 0;
  std::vector<rtpmidid::poller_t::timer_t> others;
  auto self = std::make_unique<rtpmidid::poller_t::timer_t>();
  auto token = std::make_shared<int>(0);
  std::weak_ptr<int> alive = token;
  std::function<void()> tick = [&] {
    calls++;
    if (calls < 5) {
      *self = rtpmidid::poller.add_timer_event(10ms, tick);
      for (int i = 0; i < 64; i++) {
        others.push_back(rtpmidid::poller.add_timer_event(10s, [] {}));
      }
    }
  };
  *self = rtpmidid::poller.add_timer_event(10ms, [&, token = std::move(token)] {
    calls++;
    ASSERT_FALSE(alive.expired());
    *self = rtpmidid::poller.add_timer_event(10ms, tick);
    for (int i = 0; i < 64; i++) {
      others.push_back(rtpmidid::poller.add_timer_event(10s, [] {}));
    }
    ASSERT_FALSE(alive.expired());
  });

  poller_wait_until([&] { return calls >= 5; }, 1000ms);
  ASSERT_EQUAL(calls, 5);
  // The long timers are still pending and must not have run.
  ASSERT_EQUAL(others.size(), 4 * 64);
  others.clear();
  self->disable();
}

/// A callback that destroys the object holding its timer_t, as a peer timeout
/// does when it disconnects itself: the owner's destructor cancels a timer
/// that has already fired, and the closure must survive it.
void test_timer_callback_destroys_its_owner() {
  struct owner_t {
    rtpmidid::poller_t::timer_t timer;
  };
  auto owner = std::make_unique<owner_t>();
  auto token = std::make_shared<int>(0);
  std::weak_ptr<int> alive = token;
  bool fired = false;
  owner->timer = rtpmidid::poller.add_timer_event(
      10ms, [&owner, &fired, &alive, token = std::move(token)] {
        fired = true;
        owner.reset();
        ASSERT_FALSE(alive.expired());
      });

  poller_wait_until([&] { return owner == nullptr; }, 1000ms);
  ASSERT_TRUE(owner == nullptr);
  ASSERT_TRUE(fired);
  // The poller must be clean after the erase that happened during the callback.
  poller_wait_for(30ms);
}

/// Timers are one-shot and the entry is removed when it fires, even if the
/// callback does not touch its timer_t: a callback that did leave an entry
/// behind made the next wait run it again (forever with the callback in place,
/// bad_function_call once the callback was moved out before calling it).
void test_one_shot_timer_is_removed_after_firing() {
  int first = 0;
  int second = 0;
  auto timer = rtpmidid::poller.add_timer_event(10ms, [&first] { first++; });
  auto later = rtpmidid::poller.add_timer_event(20ms, [&second] { second++; });

  poller_wait_until([&] { return second > 0; }, 1000ms);
  ASSERT_EQUAL(first, 1);
  ASSERT_EQUAL(second, 1);

  poller_wait_for(50ms);
  ASSERT_EQUAL(first, 1);
  ASSERT_EQUAL(second, 1);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_timer_event_order),
      TEST(test_wait_ms),
      TEST(test_timer_callback_cancels_itself),
      TEST(test_timer_callback_rearms_and_adds_timers),
      TEST(test_timer_callback_destroys_its_owner),
      TEST(test_one_shot_timer_is_removed_after_firing),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}
