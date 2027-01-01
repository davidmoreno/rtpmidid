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
#include "./aseq.hpp"
#include "settings.hpp"
#include <algorithm>
#include <alsa/seq.h>
#include <alsa/seq_event.h>
#include <alsa/timer.h>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <rtpmidid/logger.hpp>

namespace rtpmididns {
void error_handler(const char *file, int line, const char *function, int err,
                   const char *fmt, ...) {
  // NOLINTNEXTLINE
  va_list arg;
  std::string msg;
  // NOLINTNEXTLINE
  char buffer[1024];

  if (err == ENOENT) /* Ignore those misleading "warnings" */
    return;
  // NOLINTNEXTLINE
  va_start(arg, fmt);
  // NOLINTNEXTLINE
  vsprintf(buffer, fmt, arg);
  // NOLINTNEXTLINE
  msg += buffer;
  if (err) {
    msg += ": ";
    msg += snd_strerror(err);
  }
  // NOLINTNEXTLINE
  va_end(arg);
  std::string filename = "alsa/";
  filename += file;
  ERROR("{}", msg);
}

snd_seq_addr_t *get_other_ev_client_port(snd_seq_event_t *ev,
                                         uint8_t client_id) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
  auto &connect = ev->data.connect;
  if (connect.sender.client != client_id) {
    return &connect.sender;
  } else {
    return &connect.dest;
  }
}
snd_seq_addr_t *get_my_ev_client_port(snd_seq_event_t *ev, uint8_t client_id) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
  auto &connect = ev->data.connect;
  if (connect.sender.client == client_id) {
    return &connect.sender;
  } else {
    return &connect.dest;
  }
}
aseq_t::aseq_t(std::string _name) : name(std::move(_name)), seq(nullptr) {
  snd_lib_error_set_handler(error_handler);
  if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) <
      0) {
    throw alsa_connect_exception(
        "Can't open sequencer. Maybe user has no permissions.");
  }
  snd_seq_set_client_name(seq, name.c_str());

  // Increase seq client pool sizes to 2000, which is the maximum allowed by the
  // kernel
  // TODO: make this configurable?
  snd_seq_client_pool_alloca(&pool);
  int result;
  if ((result = snd_seq_get_client_pool(seq, pool)) < 0) {
    ERROR("Failed to get pool: {}", snd_strerror(result));
  } else {
    snd_seq_client_pool_set_input_pool(pool, 2000);
    snd_seq_client_pool_set_output_pool(pool, 2000);

    if ((result = snd_seq_set_client_pool(seq, pool)) < 0) {
      ERROR("Failed to set pool: {}", snd_strerror(result));
    }
  }

  // TODO: these buffer sizes should probably be configurable or pinned to pool
  // size in bytes
  snd_seq_set_input_buffer_size(seq, 65536);
  snd_seq_set_output_buffer_size(seq, 65536);

  snd_seq_client_info_t *info = nullptr;
  snd_seq_client_info_malloc(&info);
  snd_seq_get_client_info(seq, info);
  client_id = snd_seq_client_info_get_client(info);
  snd_seq_client_info_free(info);

  deadline_tolerance_ms = settings.playout.missed_deadline_tolerance_ms;
  execute_lateness_samples.set_window_ms(settings.playout.sample_window_ms);
  queue = snd_seq_alloc_named_queue(seq, name.c_str());
  if (queue < 0) {
    WARNING("Could not create ALSA playout queue: {}", snd_strerror(queue));
    queue = -1;
  } else {
    snd_seq_queue_timer_t *qt = nullptr;
    if (snd_seq_queue_timer_malloc(&qt) >= 0) {
      if (snd_seq_get_queue_timer(seq, queue, qt) >= 0) {
        snd_timer_id_t *tid = nullptr;
        snd_timer_id_alloca(&tid);
        snd_timer_id_set_class(tid, SND_TIMER_CLASS_GLOBAL);
        snd_timer_id_set_sclass(tid, SND_TIMER_SCLASS_NONE);
        snd_timer_id_set_card(tid, 0);
        snd_timer_id_set_device(tid, SND_TIMER_GLOBAL_HRTIMER);
        snd_timer_id_set_subdevice(tid, 0);
        snd_seq_queue_timer_set_type(qt, SND_SEQ_TIMER_ALSA);
        snd_seq_queue_timer_set_id(qt, tid);
        int res = snd_seq_set_queue_timer(seq, queue, qt);
        if (res < 0) {
          WARNING("ALSA HR timer unavailable for queue {} ({}), using system "
                  "timer",
                  queue, snd_strerror(res));
          snd_timer_id_set_device(tid, SND_TIMER_GLOBAL_SYSTEM);
          snd_seq_queue_timer_set_id(qt, tid);
          res = snd_seq_set_queue_timer(seq, queue, qt);
          if (res < 0) {
            WARNING("Could not configure ALSA queue timer: {}",
                    snd_strerror(res));
          }
        }
      } else {
        WARNING("Could not read ALSA queue timer configuration");
      }
      snd_seq_queue_timer_free(qt);
    }
    int res = snd_seq_start_queue(seq, queue, nullptr);
    if (res < 0) {
      WARNING("Could not start ALSA playout queue {}: {}", queue,
              snd_strerror(res));
    }
  }

  auto poller_count = snd_seq_poll_descriptors_count(seq, POLLIN);
  // NOLINTNEXTLINE
  auto pfds = std::make_unique<struct pollfd[]>(poller_count);
  auto poller_count_check =
      snd_seq_poll_descriptors(seq, pfds.get(), poller_count, POLLIN);
  if (poller_count != poller_count_check) {
    throw rtpmidid::exception("ALSA seq poller count does not match. {} != {}",
                              poller_count, poller_count_check);
  }
  // DEBUG("Got {} pollers", poller_count);
  for (int i = 0; i < poller_count; i++) {
    // fds.push_back(pfds[i].fd);
    // DEBUG("Adding fd {} as alsa seq", pfds[i].fd);
    aseq_listener.emplace_back(
        rtpmidid::poller.add_fd_in(pfds[i].fd, [this](int) {
          // INFO("New event at alsa seq");
          this->read_ready();
        }));
  }
  read_ready();
}

aseq_t::~aseq_t() {
  // for (auto fd : fds) {
  //   try {
  //     poller.remove_fd(fd);
  //   } catch (rtpmidid::exception &e) {
  //     ERROR("Error removing aseq socket: {}", e.what());
  //   }
  // }
  aseq_listener.clear();
  if (queue >= 0) {
    snd_seq_free_queue(seq, queue);
    queue = -1;
  }
  snd_seq_close(seq);
  snd_config_update_free_global();
}

/**
 * @short data is ready at the sequencer to read
 *
 * FUTURE OPTIMIZATION: Instead of sending events one by one, send them in
 *                      groups that go to the same port. This will save some
 *                      bandwidth.
 */
void aseq_t::read_ready() {
  snd_seq_event_t *ev = nullptr;
  while (snd_seq_event_input(seq, &ev) > 0) {
    // DEBUG("ALSA MIDI event: {}, pending: {} / {}", ev->type, pending,
    // snd_seq_event_input_pending(seq, 0));

    switch (ev->type) {
    case SND_SEQ_EVENT_PORT_SUBSCRIBED: {
      // auto client = std::make_shared<rtpmidid::rtpclient>(name);
      std::string name;
      snd_seq_addr_t *other = get_other_ev_client_port(ev, client_id);
      snd_seq_addr_t *me = get_my_ev_client_port(ev, client_id);

      INFO("Event source if {}:{}", ev->source.client, ev->source.port);

      name = get_client_name(other);

      INFO("New ALSA connection {} from port {}:{} -> {}:{}", name,
           other->client, other->port, me->client, me->port);

      if (other->client != client_id && me->client != client_id) {
        INFO("This connection is not to me. Ignore.");
        continue;
      }

      subscribe_event[me->port](port_t(other->client, other->port), name);
      if (me->client == other->client) {
        // This is an internal connection, should send subscribe from the other
        // side too
        name = get_client_name(me);
        INFO("New ALSA connection from port {} ({}:{}) (internal)", name,
             me->client, me->port);
        subscribe_event[other->port](port_t(me->client, me->port), name);
      }
    } break;
    case SND_SEQ_EVENT_PORT_UNSUBSCRIBED: {
      snd_seq_addr_t *other = get_other_ev_client_port(ev, client_id);
      snd_seq_addr_t *me = get_my_ev_client_port(ev, client_id);
      DEBUG("Disconnected {}:{} -> {}:{}", other->client, other->port,
            me->client, me->port);

      if (other->client != client_id && me->client != client_id) {
        INFO("This disconnection is not to me. Ignore.");
        continue;
      }

      unsubscribe_event[me->port](port_t(other->client, other->port));
      if (me->client == other->client) {
        // This is an internal connection, should send unsubscribe from the
        // other side too
        unsubscribe_event[other->port](port_t(me->client, me->port));
      }
    } break;
    // case SND_SEQ_EVENT_NOTE:
    case SND_SEQ_EVENT_CLOCK:
    case SND_SEQ_EVENT_START:
    case SND_SEQ_EVENT_CONTINUE:
    case SND_SEQ_EVENT_STOP:
    case SND_SEQ_EVENT_NOTEOFF:
    case SND_SEQ_EVENT_NOTEON:
    case SND_SEQ_EVENT_KEYPRESS:
    case SND_SEQ_EVENT_CONTROLLER:
    case SND_SEQ_EVENT_PGMCHANGE:
    case SND_SEQ_EVENT_CHANPRESS:
    case SND_SEQ_EVENT_PITCHBEND:
    case SND_SEQ_EVENT_SYSEX:
    case SND_SEQ_EVENT_QFRAME:
    case SND_SEQ_EVENT_SENSING: {
      auto myport = ev->dest.port;
      auto me = midi_event.find(myport);
      if (me != midi_event.end())
        me->second(ev);
    } break;
    case SND_SEQ_EVENT_PORT_START: {
      auto name = get_client_name(&ev->data.addr);
      auto type = get_client_type(&ev->data.addr);
      auto port = port_t(ev->data.addr.client, ev->data.addr.port);
      DEBUG("Client start {} {} {}", name, type, port);
      added_port_announcement(name, type, port);
    } break;
    case SND_SEQ_EVENT_PORT_EXIT: {
      auto port = port_t(ev->data.addr.client, ev->data.addr.port);
      DEBUG("Client exit {}", port);
      removed_port_announcement(port);
    } break;
    default:
      static std::array<bool, SND_SEQ_EVENT_NONE + 1> warning_raised{};
      // assert(ev->type < warning_raised.size());
      // NOLINTNEXTLINE
      if (!warning_raised[ev->type]) {

        // NOLINTNEXTLINE
        warning_raised[ev->type] = true;
        WARNING("This event type {} is not managed yet", ev->type);
      }
      break;
    }
  }
}

uint8_t aseq_t::create_port(const std::string &name, bool do_export) {
  auto caps = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE |
              SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
  auto type = SND_SEQ_TYPE_INET;

  if (!do_export) {
    caps |= SND_SEQ_PORT_CAP_NO_EXPORT;
  }

  auto port = snd_seq_create_simple_port(seq, name.c_str(), caps, type);

  return port;
}

void aseq_t::remove_port(uint8_t port) {
  snd_seq_delete_port(seq, port);
  midi_event.erase(port);
}

/// True if the character can separate two words in an ALSA name.
static bool name_token_boundary(char c) {
  return c == ' ' || c == '-' || c == '_' || c == ':' || c == '/' || c == '\t';
}

/// Case insensitive substring search that only matches whole words.
///
/// This avoids client names that are a substring of a longer word, as "Pea"
/// matching the port "Peak MIDI 1".
static bool contains_word(const std::string &haystack,
                          const std::string &needle) {
  if (needle.empty() || needle.size() > haystack.size())
    return false;

  auto equal_ci = [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) ==
           std::tolower(static_cast<unsigned char>(b));
  };

  for (size_t i = 0; i + needle.size() <= haystack.size(); i++) {
    if (!std::equal(needle.begin(), needle.end(), haystack.begin() + i,
                    equal_ci))
      continue;
    if (i > 0 && !name_token_boundary(haystack[i - 1]))
      continue;
    if (i + needle.size() < haystack.size() &&
        !name_token_boundary(haystack[i + needle.size()]))
      continue;
    return true;
  }
  return false;
}

std::string aseq_join_names(const std::string &client_name,
                            const std::string &port_name) {
  if (client_name.empty())
    return port_name;
  if (port_name.empty())
    return client_name;

  // Many times the port name already includes the whole client name.
  if (contains_word(port_name, client_name))
    return port_name;
  if (contains_word(client_name, port_name))
    return client_name;

  return FMT::format("{}-{}", client_name, port_name);
}

std::vector<std::string> get_ports(aseq_t *seq) {
  std::vector<std::string> ret;

  snd_seq_client_info_t *cinfo = nullptr;
  snd_seq_port_info_t *pinfo = nullptr;

  snd_seq_client_info_alloca(&cinfo);
  snd_seq_port_info_alloca(&pinfo);
  snd_seq_client_info_set_client(cinfo, -1);
  // DEBUG("Looking for outputs");

  while (snd_seq_query_next_client(seq->seq, cinfo) >= 0) {
    [[maybe_unused]] int count = 0;

    // DEBUG("Test if client {}", snd_seq_client_info_get_name(cinfo));
    snd_seq_port_info_set_client(pinfo, snd_seq_client_info_get_client(cinfo));
    snd_seq_port_info_set_port(pinfo, -1);
    while (snd_seq_query_next_port(seq->seq, pinfo) >= 0) {
      // DEBUG("Test if port {}:{}", snd_seq_client_info_get_name(cinfo),
      // snd_seq_port_info_get_name(pinfo));
      if (!(snd_seq_port_info_get_capability(pinfo) &
            SND_SEQ_PORT_CAP_NO_EXPORT)) {
        auto name = FMT::format("{}:{}", snd_seq_client_info_get_name(cinfo),
                                snd_seq_port_info_get_name(pinfo));
        ret.push_back(std::move(name));
        count++;
      }
    }
  }

  return ret;
}

std::string aseq_t::get_client_name(snd_seq_addr_t *addr) {
  snd_seq_client_info_t *client_info = nullptr;
  snd_seq_client_info_malloc(&client_info);
  snd_seq_get_any_client_info(seq, addr->client, client_info);
  std::string client_name = snd_seq_client_info_get_name(client_info);

  snd_seq_port_info_t *port_info = nullptr;
  snd_seq_port_info_malloc(&port_info);
  snd_seq_get_any_port_info(seq, addr->client, addr->port, port_info);
  std::string port_name = snd_seq_port_info_get_name(port_info);

  snd_seq_client_info_free(client_info);
  snd_seq_port_info_free(port_info);

  return aseq_join_names(client_name, port_name);
}

aseq_t::client_type_e get_type_by_seq_type(int type) {
  // Known types so far.. may be increased later? Dont know how to make it more
  // future proof. If change here, quite probably will be incompatible changes
  // DEBUG("Type: {:b}", type);
  if (type & 0b01'00000000'00000000) {
    return aseq_t::client_type_e::TYPE_HARDWARE;
  } else if (type == 0x02) {
    return aseq_t::client_type_e::TYPE_HARDWARE;
  } else {
    return aseq_t::client_type_e::TYPE_SOFTWARE;
  }
}

aseq_t::client_type_e aseq_t::get_client_type(snd_seq_addr_t *addr) {
  // get client type using snd_seq_port_info_get_type(const snd_seq_port_info_t
  // *info);
  snd_seq_client_info_t *client_info = nullptr;
  snd_seq_client_info_malloc(&client_info);
  snd_seq_get_any_client_info(seq, addr->client, client_info);
  std::string client_name = snd_seq_client_info_get_name(client_info);

  snd_seq_port_info_t *port_info = nullptr;
  snd_seq_port_info_malloc(&port_info);
  snd_seq_get_any_port_info(seq, addr->client, addr->port, port_info);
  std::string port_name = snd_seq_port_info_get_name(port_info);

  auto type = snd_seq_client_info_get_type(client_info);
  // snd_seq_port_info_get_type(port_info);

  snd_seq_client_info_free(client_info);
  snd_seq_port_info_free(port_info);

  return get_type_by_seq_type(type);
}

static void disconnect_port_at_subs(snd_seq_t *seq,
                                    snd_seq_query_subscribe_t *subs,
                                    uint8_t port) {
  snd_seq_port_subscribe_t *port_sub = nullptr;
  snd_seq_port_subscribe_alloca(&port_sub);

  for (auto type : {SND_SEQ_QUERY_SUBS_READ, SND_SEQ_QUERY_SUBS_WRITE}) {
    snd_seq_query_subscribe_set_type(subs, type);
    snd_seq_query_subscribe_set_index(subs, 0);
    while (snd_seq_query_port_subscribers(seq, subs) >= 0) {
      const snd_seq_addr_t *addr = nullptr;
      const snd_seq_addr_t *root = nullptr;
      if (snd_seq_query_subscribe_get_type(subs) == SND_SEQ_QUERY_SUBS_READ) {
        addr = snd_seq_query_subscribe_get_addr(subs);
        root = snd_seq_query_subscribe_get_root(subs);
      } else {
        root = snd_seq_query_subscribe_get_addr(subs);
        addr = snd_seq_query_subscribe_get_root(subs);
      }

      DEBUG("Disconnect {}:{} -> {}:{}", root->client, root->port, addr->client,
            addr->port);

      snd_seq_port_subscribe_set_sender(port_sub, root);
      snd_seq_port_subscribe_set_dest(port_sub, addr);
      if (snd_seq_unsubscribe_port(seq, port_sub) < 0) {
        ERROR("Could not disconenct ALSA seq ports: {}:{} -> {}:{}",
              root->client, root->port, addr->client, addr->port);
      }

      snd_seq_query_subscribe_set_index(
          subs, snd_seq_query_subscribe_get_index(subs) + 1);
    }
  }
}

void aseq_t::disconnect_port(uint8_t port) {
  DEBUG("Disconnect alsa port {}", port);
  snd_seq_query_subscribe_t *subs = nullptr;
  snd_seq_port_info_t *portinfo = nullptr;

  snd_seq_port_info_alloca(&portinfo);
  if (snd_seq_get_port_info(seq, port, portinfo) < 0) {
    throw rtpmidid::exception("Error getting port info");
  }

  snd_seq_query_subscribe_alloca(&subs);
  snd_seq_query_subscribe_set_root(subs, snd_seq_port_info_get_addr(portinfo));

  disconnect_port_at_subs(seq, subs, port);
}

aseq_t::connection_t aseq_t::connect(const port_t &from, const port_t &to) {
  DEBUG("Connect alsa ports {} -> {}", from.to_string(), to.to_string());

  if (from.client == client_id) {
    int res = snd_seq_connect_to(seq, from.port, to.client, to.port);
    if (res == -16) {
      WARNING("ALSA seq error 16: {} -> {}. Already connected?",
              from.to_string(), to.to_string());
      return aseq_t::connection_t(shared_from_this(), from, to);
    }
    if (res < 0) {
      throw rtpmidid::exception("Failed connection: {} -> {}: {} ({})",
                                from.to_string(), to.to_string(),
                                snd_strerror(res), res);
    }
  } else if (to.client == client_id) {
    int res = snd_seq_connect_from(seq, to.port, from.client, from.port);
    if (res == -16) {
      WARNING("ALSA seq error 16: {} -> {}. Already connected?",
              from.to_string(), to.to_string());
      return aseq_t::connection_t(shared_from_this(), from, to);
    }
    if (res < 0) {
      throw rtpmidid::exception("Failed connection: {} -> {}: {} ({})",
                                from.to_string(), to.to_string(),
                                snd_strerror(res), res);
    }
  } else {
    ERROR("Can not connect ports I'm not part of.");
    throw rtpmidid::exception("Can not connect ports I'm not part of.");
  }
  return aseq_t::connection_t(shared_from_this(), from, to);
}

void aseq_t::disconnect(const port_t &from, const port_t &to) {
  DEBUG("Disconnect alsa ports {} <> {}", from.to_string(), to.to_string());
  bool done = false;
  if (from.client == client_id) {
    int res = snd_seq_disconnect_to(seq, from.port, to.client, to.port);
    if (res < 0) {
      ERROR("Failed disconnection: {} -> {}: {} ({})", from.to_string(),
            to.to_string(), snd_strerror(res), res);
      // throw rtpmidid::exception("Failed disconnection: {} -> {}: {} ({})",
      //                           from.to_string(), to.to_string(),
      //                           snd_strerror(res), res);
    }
    DEBUG("Disconnected {} -> {}", from.to_string(), to.to_string());
    done = true;
  }
  if (to.client == client_id) {
    int res = snd_seq_disconnect_from(seq, to.port, from.client, from.port);
    if (res < 0) {
      ERROR("Failed disconnection: {} -> {}: {} ({})", to.to_string(),
            from.to_string(), snd_strerror(res), res);
      // throw rtpmidid::exception("Failed disconnection: {} -> {}: {} ({})",
      //                           from.to_string(), to.to_string(),
      //                           snd_strerror(res), res);
    }
    DEBUG("Disconnected {} -> {}", to.to_string(), from.to_string());
    done = true;
  }
  if (!done) {
    ERROR("Can not disconnect ports I'm not part of.");
    throw rtpmidid::exception("Can not disconnect ports I'm not part of.");
  }
}

bool aseq_t::disconnect_if_connected(const port_t &from, const port_t &to) {
  if (from.client != client_id && to.client != client_id) {
    return false;
  }
  bool disconnected = false;
  if (from.client == client_id) {
    if (snd_seq_disconnect_to(seq, from.port, to.client, to.port) >= 0) {
      DEBUG("Disconnected {} -> {}", from.to_string(), to.to_string());
      disconnected = true;
    }
  }
  if (to.client == client_id) {
    if (snd_seq_disconnect_from(seq, to.port, from.client, from.port) >= 0) {
      DEBUG("Disconnected {} -> {}", to.to_string(), from.to_string());
      disconnected = true;
    }
  }
  return disconnected;
}

/// List all devices
uint8_t aseq_t::find_device(const std::string &name) {
  snd_seq_client_info_t *cinfo = nullptr;
  int retv = -1;

  int ret = snd_seq_client_info_malloc(&cinfo);
  if (ret != 0)
    throw rtpmidid::exception("Error allocating memory for alsa clients");

  snd_seq_client_info_set_client(cinfo, -1);
  while (snd_seq_query_next_client(seq, cinfo) >= 0) {
    int cid = snd_seq_client_info_get_client(cinfo);
    if (cid < 0) {
      throw rtpmidid::exception("Error getting client info");
    }
    const char *cname = snd_seq_client_info_get_name(cinfo);
    if (name == cname) {
      retv = cid;
      break;
    }
  }
  snd_seq_client_info_free(cinfo);

  if (retv < 0) {
    throw rtpmidid::exception("Device not found");
  }

  return retv;
}

/// List all ports of a device
uint8_t aseq_t::find_port(uint8_t device_id, const std::string &name) {
  int retv = -1;
  snd_seq_port_info_t *pinfo = nullptr;

  int ret = snd_seq_port_info_malloc(&pinfo);
  if (ret != 0)
    throw rtpmidid::exception("Error allocating memory for alsa ports");

  snd_seq_port_info_set_client(pinfo, device_id);

  snd_seq_port_info_set_port(pinfo, -1);
  while (snd_seq_query_next_port(seq, pinfo) >= 0) {
    int pid = snd_seq_port_info_get_port(pinfo);
    if (pid < 0) {
      throw rtpmidid::exception("Error getting client info");
    }
    const char *pname = snd_seq_port_info_get_name(pinfo);

    if (name == pname) {
      retv = pid;
      break;
    }
  }

  snd_seq_port_info_free(pinfo);

  if (retv < 0) {
    throw rtpmidid::exception("Port not found");
  }

  return retv;
}

void aseq_t::for_devices(
    std::function<void(uint8_t, const std::string &, aseq_t::client_type_e)>
        func) {
  snd_seq_client_info_t *cinfo;

  int ret = snd_seq_client_info_malloc(&cinfo);
  if (ret != 0)
    throw rtpmidid::exception("Error allocating memory for alsa clients");

  snd_seq_client_info_set_client(cinfo, -1);
  while (snd_seq_query_next_client(seq, cinfo) >= 0) {
    int cid = snd_seq_client_info_get_client(cinfo);
    if (cid < 0) {
      throw rtpmidid::exception("Error getting client info");
    }
    auto cname = snd_seq_client_info_get_name(cinfo);
    auto type = get_type_by_seq_type(snd_seq_client_info_get_type(cinfo));
    // DEBUG("Client {} {} {:b}", cid, cname,
    // snd_seq_client_info_get_type(cinfo));

    func(cid, cname, type);
  }
  snd_seq_client_info_free(cinfo);
}

void aseq_t::for_ports(uint8_t device_id,
                       std::function<void(uint8_t, const std::string &)> func) {
  snd_seq_port_info_t *pinfo;

  int ret = snd_seq_port_info_malloc(&pinfo);
  if (ret != 0)
    throw rtpmidid::exception("Error allocating memory for alsa ports");

  snd_seq_port_info_set_client(pinfo, device_id);

  snd_seq_port_info_set_port(pinfo, -1);
  while (snd_seq_query_next_port(seq, pinfo) >= 0) {
    int pid = snd_seq_port_info_get_port(pinfo);
    if (pid < 0) {
      throw rtpmidid::exception("Error getting client info");
    }
    const char *pname = snd_seq_port_info_get_name(pinfo);

    func(pid, pname);
  }

  snd_seq_port_info_free(pinfo);
}

void aseq_t::for_port_infos(uint8_t device_id,
                            std::function<void(const port_info_t &)> func) {
  snd_seq_port_info_t *pinfo = nullptr;
  if (snd_seq_port_info_malloc(&pinfo) != 0) {
    throw rtpmidid::exception("Error allocating memory for alsa ports");
  }

  snd_seq_port_info_set_client(pinfo, device_id);
  snd_seq_port_info_set_port(pinfo, -1);
  while (snd_seq_query_next_port(seq, pinfo) >= 0) {
    port_info_t info;
    info.port = static_cast<uint8_t>(snd_seq_port_info_get_port(pinfo));
    const char *pname = snd_seq_port_info_get_name(pinfo);
    info.name = pname ? pname : "";
    info.capability =
        static_cast<unsigned int>(snd_seq_port_info_get_capability(pinfo));
    func(info);
  }

  snd_seq_port_info_free(pinfo);
}

void aseq_t::for_connections_directed(
    const port_t &port,
    std::function<void(const port_t &other, bool outgoing)> func) {
  snd_seq_query_subscribe_t *subs = nullptr;
  if (snd_seq_query_subscribe_malloc(&subs) != 0) {
    throw rtpmidid::exception("Error allocating memory for ALSA subscribers");
  }

  snd_seq_addr_t addr;
  addr.client = port.client;
  addr.port = port.port;
  snd_seq_query_subscribe_set_root(subs, &addr);

  // READ subscriptions rooted at this port are the ports it sends to
  // ("Connecting To"); WRITE subscriptions are the ports sending to it
  // ("Connected From").
  for (auto [type, outgoing] : {std::pair{SND_SEQ_QUERY_SUBS_READ, true},
                                std::pair{SND_SEQ_QUERY_SUBS_WRITE, false}}) {
    snd_seq_query_subscribe_set_type(subs, type);
    snd_seq_query_subscribe_set_index(subs, 0);
    while (snd_seq_query_port_subscribers(seq, subs) >= 0) {
      const snd_seq_addr_t *other = snd_seq_query_subscribe_get_addr(subs);
      if (other)
        func(port_t(other->client, other->port), outgoing);
      snd_seq_query_subscribe_set_index(
          subs, snd_seq_query_subscribe_get_index(subs) + 1);
    }
  }

  snd_seq_query_subscribe_free(subs);
}

bool aseq_t::subscribe_ports(const port_t &from, const port_t &to) {
  if (!seq)
    throw rtpmidid::exception("ALSA sequencer not open");
  snd_seq_addr_t sender{from.client, from.port};
  snd_seq_addr_t dest{to.client, to.port};
  snd_seq_port_subscribe_t *sub = nullptr;
  snd_seq_port_subscribe_alloca(&sub);
  snd_seq_port_subscribe_set_sender(sub, &sender);
  snd_seq_port_subscribe_set_dest(sub, &dest);
  if (snd_seq_get_port_subscription(seq, sub) >= 0)
    return false;
  int res = snd_seq_subscribe_port(seq, sub);
  if (res < 0)
    throw rtpmidid::exception("Failed ALSA connection {}:{} -> {}:{}: {} ({})",
                              from.client, from.port, to.client, to.port,
                              snd_strerror(res), res);
  return true;
}

bool aseq_t::unsubscribe_ports(const port_t &from, const port_t &to) {
  if (!seq)
    throw rtpmidid::exception("ALSA sequencer not open");
  snd_seq_addr_t sender{from.client, from.port};
  snd_seq_addr_t dest{to.client, to.port};
  snd_seq_port_subscribe_t *sub = nullptr;
  snd_seq_port_subscribe_alloca(&sub);
  snd_seq_port_subscribe_set_sender(sub, &sender);
  snd_seq_port_subscribe_set_dest(sub, &dest);
  if (snd_seq_get_port_subscription(seq, sub) < 0)
    return false;
  int res = snd_seq_unsubscribe_port(seq, sub);
  if (res < 0)
    throw rtpmidid::exception(
        "Failed ALSA disconnection {}:{} -> {}:{}: {} ({})", from.client,
        from.port, to.client, to.port, snd_strerror(res), res);
  return true;
}

void aseq_t::for_connections(const port_t &port,
                             std::function<void(const port_t &)> func) {
  snd_seq_query_subscribe_t *subs;
  snd_seq_query_subscribe_malloc(&subs);

  snd_seq_addr_t addr;
  addr.client = port.client;
  addr.port = port.port;
  snd_seq_query_subscribe_set_root(subs, &addr);

  // First do for read
  snd_seq_query_subscribe_set_type(subs, SND_SEQ_QUERY_SUBS_READ);
  snd_seq_query_subscribe_set_index(subs, 0);
  while (snd_seq_query_port_subscribers(seq, subs) >= 0) {
    const snd_seq_addr_t *sender = snd_seq_query_subscribe_get_addr(subs);
    port_t p{sender->client, sender->port};
    // bool is_input = snd_seq_query_subscribe_get_type(subs) &
    // SND_SEQ_QUERY_SUBS_READ; bool is_output =
    // snd_seq_query_subscribe_get_type(subs) & SND_SEQ_QUERY_SUBS_WRITE;
    func(p);
    snd_seq_query_subscribe_set_index(
        subs, snd_seq_query_subscribe_get_index(subs) + 1);
  }
  // Now do for write
  snd_seq_query_subscribe_set_type(subs, SND_SEQ_QUERY_SUBS_WRITE);
  snd_seq_query_subscribe_set_index(subs, 0);
  while (snd_seq_query_port_subscribers(seq, subs) >= 0) {
    const snd_seq_addr_t *sender = snd_seq_query_subscribe_get_addr(subs);
    port_t p{sender->client, sender->port};
    // bool is_input = snd_seq_query_subscribe_get_type(subs) &
    // SND_SEQ_QUERY_SUBS_READ; bool is_output =
    // snd_seq_query_subscribe_get_type(subs) & SND_SEQ_QUERY_SUBS_WRITE;
    func(p);
    snd_seq_query_subscribe_set_index(
        subs, snd_seq_query_subscribe_get_index(subs) + 1);
  }

  snd_seq_query_subscribe_free(subs);
}

playout_status_t aseq_t::playout_status() {
  const auto now = now_local();
  execute_lateness_samples.prune(now);
  playout_status_t status;
  status.executed_events = executed_events;
  status.missed_deadlines = missed_deadlines;
  status.max_missed_ms = max_missed_ms;
  status.execute_lateness_p95_ms = execute_lateness_samples.percentile_ms(0.95);
  status.execute_lateness_p99_ms = execute_lateness_samples.percentile_ms(0.99);
  status.max_execute_lateness_ms = max_execute_lateness_ms;
  status.schedule_failures = schedule_failures;
  status.pool_failures = pool_failures;
  status.fallback_to_direct = fallback_to_direct;
  status.dropped_events = dropped_events;
  status.queue = queue;
  return status;
}

void aseq_t::send_midi_to_subs(uint8_t source_port,
                               mididata_to_alsaevents_t &encoder,
                               const mididata_t &data) {
  send_midi_impl(source_port, encoder, data, true, 0, 0);
}

void aseq_t::send_midi_to_port(uint8_t source_port,
                               mididata_to_alsaevents_t &encoder,
                               const mididata_t &data, uint8_t dest_client,
                               uint8_t dest_port) {
  send_midi_impl(source_port, encoder, data, false, dest_client, dest_port);
}

void aseq_t::send_midi_impl(uint8_t source_port,
                            mididata_to_alsaevents_t &encoder,
                            const mididata_t &data, bool to_subs,
                            uint8_t dest_client, uint8_t dest_port) {
  if (!seq || data.size() == 0) {
    return;
  }
  const auto now = now_local();
  const bool future = data.play_at > now && queue >= 0;

  snd_seq_real_time_t target{};
  bool absolute = false;
  if (future) {
    snd_seq_queue_status_t *qstatus = nullptr;
    snd_seq_queue_status_alloca(&qstatus);
    int64_t delta_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(data.play_at - now)
            .count();
    if (snd_seq_get_queue_status(seq, queue, qstatus) >= 0) {
      const auto *qnow = snd_seq_queue_status_get_real_time(qstatus);
      int64_t sec = int64_t(qnow->tv_sec) + delta_ns / 1000000000;
      int64_t nsec = int64_t(qnow->tv_nsec) + delta_ns % 1000000000;
      if (nsec >= 1000000000) {
        sec++;
        nsec -= 1000000000;
      } else if (nsec < 0) {
        sec--;
        nsec += 1000000000;
      }
      target.tv_sec = unsigned(sec);
      target.tv_nsec = unsigned(nsec);
      absolute = true;
    } else {
      // Fall back to relative real time if the queue status cannot be read.
      target.tv_sec = unsigned(delta_ns / 1000000000);
      target.tv_nsec = unsigned(delta_ns % 1000000000);
      absolute = false;
    }
  }

  auto reader = rtpmidid::io_bytes_reader(data);
  encoder.mididata_to_evs_f(reader, [&](snd_seq_event_t *ev) {
    snd_seq_ev_set_source(ev, source_port);
    if (to_subs) {
      snd_seq_ev_set_subs(ev);
    } else {
      snd_seq_ev_set_dest(ev, dest_client, dest_port);
    }
    bool scheduled = future;
    if (future) {
      snd_seq_ev_schedule_real(ev, queue, absolute ? 0 : 1, &target);
    } else {
      snd_seq_ev_set_direct(ev);
    }
    int result = snd_seq_event_output(seq, ev);
    if (result < 0) {
      schedule_failures++;
      if (result == -ENOMEM) {
        pool_failures++;
      }
      WARNING_RATE_LIMIT(30,
                         "ALSA seq output error on queue {} ({}): {}. "
                         "Falling back to direct if possible.",
                         queue, scheduled ? "scheduled" : "direct",
                         snd_strerror(result));
      snd_seq_ev_set_direct(ev);
      result = snd_seq_event_output(seq, ev);
      if (result >= 0) {
        if (scheduled) {
          fallback_to_direct++;
        }
        scheduled = false;
      } else {
        dropped_events++;
        WARNING_RATE_LIMIT(30, "ALSA seq direct fallback failed: {}",
                           snd_strerror(result));
        return;
      }
    }
    executed_events++;
    if (data.play_at <= now) {
      const double lateness_ms = std::max(
          0.0, rtpmidid::duration_to_ms(
                   std::chrono::duration_cast<std::chrono::nanoseconds>(
                       now - data.play_at)));
      execute_lateness_samples.add(now, lateness_ms);
      max_execute_lateness_ms = std::max(max_execute_lateness_ms, lateness_ms);
      if (lateness_ms > deadline_tolerance_ms) {
        missed_deadlines++;
        max_missed_ms = std::max(max_missed_ms, lateness_ms);
        WARNING_RATE_LIMIT(
            30, "ALSA playout: missed deadline by {:.1f} ms ({} missed)",
            lateness_ms, missed_deadlines);
      }
    }
  });

  int result = snd_seq_drain_output(seq);
  if (result < 0) {
    schedule_failures++;
    WARNING_RATE_LIMIT(30, "ALSA seq drain output error: {}",
                       snd_strerror(result));
  }
}

// TODO: these buffer sizes should probably be configurable or pinned to pool
// size in bytes
mididata_to_alsaevents_t::mididata_to_alsaevents_t() : buffer(nullptr) {
  snd_midi_event_new(65536, &buffer);
}
mididata_to_alsaevents_t::~mididata_to_alsaevents_t() {
  if (buffer)
    snd_midi_event_free(buffer);
}

void mididata_to_alsaevents_t::mididata_to_evs_f(
    rtpmidid::io_bytes_reader &data,
    std::function<void(snd_seq_event_t *)> func) {
  snd_seq_event_t ev;

  snd_midi_event_reset_encode(buffer);

  while (data.position < data.end) {
    // DEBUG("mididata to snd_ev, left {}", data);
    auto used = snd_midi_event_encode(buffer, data.position,
                                      data.end - data.position, &ev);
    if (used <= 0) {
      ERROR("Fail encode event: {}, {}", used, data);
      data.print_hex(false);
      return;
    }
    data.position += used;
    func(&ev);
  }
}

/// Maximum data octets in one RTP-MIDI SysEx segment. RFC 6295 Section 3.3
/// allows any size, but keeping the MIDI commands small keeps the packets well
/// below a network MTU and matches the size ALSA itself uses.
constexpr size_t MAX_SYSEX_SEGMENT_DATA = 256;

void mididata_to_alsaevents_t::emit_sysex_segment(
    const uint8_t *segment_data, size_t segment_size, bool first, bool last,
    local_time_t play_at, const std::function<void(const mididata_t &)> &func) {
  sysex_segment.resize(segment_size + 2);
  sysex_segment[0] = first ? 0xF0 : 0xF7;
  if (segment_size > 0) {
    memcpy(&sysex_segment[1], segment_data, segment_size);
  }
  sysex_segment[segment_size + 1] = last ? 0xF7 : 0xF0;
  // The buffer outlives the call, so the callee may keep the pointer while it
  // sends it.
  func(mididata_t(sysex_segment.data(), sysex_segment.size(), play_at));
}

void mididata_to_alsaevents_t::ev_to_mididata_f(
    snd_seq_event_t *ev, rtpmidid::io_bytes_writer &data,
    std::function<void(const mididata_t &)> func) {
  const auto play_at = now_local();
  const auto source = uint16_t((ev->source.client << 8) | ev->source.port);
  auto state = sysex_states.find(source);

  if (ev->type != SND_SEQ_EVENT_SYSEX) {
    if (state != sysex_states.end()) {
      // This source sent another message without ending its SysEx: the command
      // is over. Close it, so the peer does not keep waiting for the rest of a
      // command that will never arrive. If only the 0xF0 was seen nothing was
      // sent to the peer, and there is nothing to close.
      WARNING_RATE_LIMIT(30,
                         "SysEx interrupted by another MIDI message "
                         "(source {}:{}). Closing it.",
                         ev->source.client, ev->source.port);
      if (state->second.segment_sent) {
        emit_sysex_segment(nullptr, 0, false, true, play_at, func);
      }
      sysex_states.erase(state);
    }

    snd_midi_event_reset_decode(buffer);
    auto ret = snd_midi_event_decode(buffer, data.position,
                                     data.end - data.position, ev);
    if (ret < 0) {
      ERROR("Could not translate alsa seq event. Do nothing.");
      return;
    }

    data.position += ret;
    const auto mididata = mididata_t(data, play_at);
    func(mididata);
    return;
  }

  // SysEx needs special care: ALSA splits long commands into several variable
  // length events (the kernel bridge flushes its 256 octet parser buffer, see
  // sound/core/seq/seq_midi.c MAX_MIDI_EVENT_BUF), and only the event that
  // starts the command carries the 0xF0 octet, only the one that ends it
  // carries the 0xF7. RTP-MIDI instead wants the command as segments with
  // continuation status octets (RFC 6295 Section 3.3, Figure 5):
  //
  //   first: F0 data.. F0    middle: F7 data.. F0    last: F7 data.. F7
  //
  // So look at the real first and last octet of the event, and remember per
  // source port if there is a command in progress.
  if ((ev->flags & SND_SEQ_EVENT_LENGTH_MASK) !=
      SND_SEQ_EVENT_LENGTH_VARIABLE) {
    // A SysEx event must be variable length: its data is outside the event. A
    // fixed length one has no valid data pointer, do not follow it.
    ERROR("SysEx event is not variable length (flags {:08X}). Ignoring.",
          ev->flags);
    return;
  }
  const auto *bytes = static_cast<const uint8_t *>(ev->data.ext.ptr);
  const size_t len = ev->data.ext.len;
  if (len == 0) {
    return;
  }

  sysex_state_t st =
      state == sysex_states.end() ? sysex_state_t{} : state->second;
  const bool has_start = bytes[0] == 0xF0;
  const bool has_end = bytes[len - 1] == 0xF7;
  const auto *payload = bytes + (has_start ? 1 : 0);
  const size_t payload_size = len - (has_start ? 1 : 0) - (has_end ? 1 : 0);

  if (has_start && st.in_sysex) {
    // The previous command never got its 0xF7: the sender cancelled or
    // restarted it. Close it with an empty "last" segment (0xF7 0xF7) so it
    // does not swallow the new command. If nothing was sent to the peer there
    // is nothing to close.
    WARNING_RATE_LIMIT(30, "New SysEx before the previous one ended. Closing "
                           "the unfinished one.");
    if (st.segment_sent) {
      emit_sysex_segment(nullptr, 0, false, true, play_at, func);
    }
    st.in_sysex = false;
  }
  if (!has_start && !st.in_sysex) {
    // We missed the beginning of this command: an event was lost, or we
    // connected in the middle of a dump. Those data octets mean nothing on
    // their own, so drop them until the next 0xF0.
    WARNING_RATE_LIMIT(30,
                       "SysEx continuation without a start ({} octets). "
                       "Dropping it until the next 0xF0.",
                       len);
    if (state != sysex_states.end()) {
      sysex_states.erase(state);
    }
    return;
  }
  if (has_start) {
    st.in_sysex = true;
    st.segment_sent = false;
  }

  size_t offset = 0;
  while (offset < payload_size) {
    const auto size = std::min(MAX_SYSEX_SEGMENT_DATA, payload_size - offset);
    const auto next = offset + size;
    emit_sysex_segment(payload + offset, size, !st.segment_sent,
                       has_end && next == payload_size, play_at, func);
    st.segment_sent = true;
    offset = next;
  }
  if (payload_size == 0 && has_end) {
    // No data octets at all: a complete "F0 F7", or a last segment without
    // data for a command whose data went in previous events.
    emit_sysex_segment(nullptr, 0, !st.segment_sent, true, play_at, func);
    st.segment_sent = true;
  }
  if (has_end) {
    st.in_sysex = false;
    st.segment_sent = false;
  }

  if (st.in_sysex) {
    sysex_states[source] = st;
  } else if (state != sysex_states.end()) {
    // The command is closed: no need to remember anything about this source.
    sysex_states.erase(state);
  }
}

} // namespace rtpmididns

const char *format_as(const snd_seq_event_type type) {
  switch (type) {
#define CASE(x)                                                                \
  case x:                                                                      \
    return #x
    CASE(SND_SEQ_EVENT_SYSTEM);
    CASE(SND_SEQ_EVENT_RESULT);
    CASE(SND_SEQ_EVENT_NOTE);
    CASE(SND_SEQ_EVENT_NOTEON);
    CASE(SND_SEQ_EVENT_NOTEOFF);
    CASE(SND_SEQ_EVENT_KEYPRESS);
    CASE(SND_SEQ_EVENT_CONTROLLER);
    CASE(SND_SEQ_EVENT_PGMCHANGE);
    CASE(SND_SEQ_EVENT_CHANPRESS);
    CASE(SND_SEQ_EVENT_PITCHBEND);
    CASE(SND_SEQ_EVENT_CONTROL14);
    CASE(SND_SEQ_EVENT_NONREGPARAM);
    CASE(SND_SEQ_EVENT_REGPARAM);
    CASE(SND_SEQ_EVENT_SONGPOS);
    CASE(SND_SEQ_EVENT_SONGSEL);
    CASE(SND_SEQ_EVENT_QFRAME);
    CASE(SND_SEQ_EVENT_TIMESIGN);
    CASE(SND_SEQ_EVENT_KEYSIGN);
    CASE(SND_SEQ_EVENT_START);
    CASE(SND_SEQ_EVENT_CONTINUE);
    CASE(SND_SEQ_EVENT_STOP);
    CASE(SND_SEQ_EVENT_CLOCK);
    CASE(SND_SEQ_EVENT_SENSING);
    CASE(SND_SEQ_EVENT_PORT_SUBSCRIBED);
    CASE(SND_SEQ_EVENT_PORT_UNSUBSCRIBED);
    CASE(SND_SEQ_EVENT_USR0);
    CASE(SND_SEQ_EVENT_USR1);
    CASE(SND_SEQ_EVENT_USR2);
    CASE(SND_SEQ_EVENT_USR3);
    CASE(SND_SEQ_EVENT_USR4);
    CASE(SND_SEQ_EVENT_USR5);
    CASE(SND_SEQ_EVENT_USR6);
    CASE(SND_SEQ_EVENT_USR7);
    CASE(SND_SEQ_EVENT_USR8);
    CASE(SND_SEQ_EVENT_USR9);
    CASE(SND_SEQ_EVENT_SYSEX);
    CASE(SND_SEQ_EVENT_BOUNCE);
    CASE(SND_SEQ_EVENT_USR_VAR0);
    CASE(SND_SEQ_EVENT_USR_VAR1);
    CASE(SND_SEQ_EVENT_USR_VAR2);
    CASE(SND_SEQ_EVENT_USR_VAR3);
    CASE(SND_SEQ_EVENT_USR_VAR4);
    CASE(SND_SEQ_EVENT_NONE);
#undef CASE
  default:
    return "Unknown";
  }
}
