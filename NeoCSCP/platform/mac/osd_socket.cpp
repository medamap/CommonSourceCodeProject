#include "osd_socket.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

namespace neo::mac {
namespace {

// The port and the address of the core are 16 bit and 32 bit values.
std::uint16_t to_port(int port) {
  return static_cast<std::uint16_t>(port);
}

// True when the error means "there is nothing to do right now".
bool is_again(int error) {
  return error == EAGAIN || error == EWOULDBLOCK;
}

}  // namespace

MacSocket::MacSocket(ISocketHost* host) : host_(host) {}

MacSocket::~MacSocket() { release_socket(); }

void MacSocket::initialize_socket() {
  for (int i = 0; i < socket_const::kMax; i++) {
    close_channel(i);
    Channel& c = channels_[i];
    c.delay = 0;
    c.r_ptr = 0;
    c.w_ptr = 0;
    c.buffer.assign(socket_const::kBufferMax, 0);
  }
  metrics_ = SocketMetrics{};
  initialized_ = true;
}

void MacSocket::release_socket() {
  for (int i = 0; i < socket_const::kMax; i++) {
    close_channel(i);
    channels_[i].delay = 0;
    channels_[i].r_ptr = 0;
    channels_[i].w_ptr = 0;
    channels_[i].buffer.clear();
  }
  initialized_ = false;
}

void MacSocket::notify_socket_connected(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  channels_[ch].connected = true;
  if (host_ != nullptr) {
    host_->notify_socket_connected(ch);
  }
}

void MacSocket::notify_socket_disconnected(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  // The reference delays the notification to the emulated device by one
  // update of the socket loop (the socket_delay of src/win32/osd_socket.cpp).
  if (channels_[ch].delay == 0) {
    channels_[ch].delay = 1;
  }
}

void MacSocket::update_socket() {
  for (int i = 0; i < socket_const::kMax; i++) {
    Channel& c = channels_[i];
    if (c.r_ptr < c.w_ptr) {
      // Get the buffers of the emulated device.
      int size0 = 0;
      int size1 = 0;
      std::uint8_t* buf0 = (host_ != nullptr) ? host_->get_socket_recv_buffer0(i, &size0, &size1) : nullptr;
      std::uint8_t* buf1 = (host_ != nullptr) ? host_->get_socket_recv_buffer1(i) : nullptr;

      std::size_t size = c.w_ptr - c.r_ptr;
      std::size_t capacity = static_cast<std::size_t>(size0) + static_cast<std::size_t>(size1);
      if (size > capacity) {
        size = capacity;
      }
      if (buf0 == nullptr || buf1 == nullptr || size == 0) {
        continue;
      }
      const char* src = c.buffer.data() + c.r_ptr;
      c.r_ptr += size;

      if (size <= static_cast<std::size_t>(size0)) {
        std::memcpy(buf0, src, size);
      } else {
        std::memcpy(buf0, src, static_cast<std::size_t>(size0));
        std::memcpy(buf1, src + size0, size - static_cast<std::size_t>(size0));
      }
      if (host_ != nullptr) {
        host_->inc_socket_recv_buffer_ptr(i, static_cast<int>(size));
      }
      metrics_.bytes_handed_over += size;
    } else if (c.delay != 0) {
      if (--c.delay == 0) {
        metrics_.deferred_notifications++;
        if (host_ != nullptr) {
          host_->notify_socket_disconnected(i);
        }
      }
    }
  }
}

bool MacSocket::initialize_socket_tcp(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return false;
  }
  Channel& c = channels_[ch];
  c.is_tcp = true;

  if (c.fd >= 0) {
    disconnect_socket(ch);
  }
  int fd = ::socket(PF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    c.mode = SocketMode::kNone;
    return false;
  }
  if (!set_non_blocking(fd)) {
    ::close(fd);
    c.mode = SocketMode::kNone;
    return false;
  }
  c.fd = fd;
  c.mode = SocketMode::kTcp;
  c.connected = false;
  c.connect_pending = false;
  c.eof = false;
  c.send_pending = false;
  c.delay = 0;
  c.r_ptr = 0;
  c.w_ptr = 0;
  return true;
}

bool MacSocket::initialize_socket_udp(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return false;
  }
  Channel& c = channels_[ch];
  c.is_tcp = false;

  disconnect_socket(ch);
  int fd = ::socket(PF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    c.mode = SocketMode::kNone;
    return false;
  }
  if (!set_non_blocking(fd)) {
    ::close(fd);
    c.mode = SocketMode::kNone;
    return false;
  }
  c.fd = fd;
  c.mode = SocketMode::kUdp;
  c.connected = false;
  c.connect_pending = false;
  c.eof = false;
  c.send_pending = false;
  c.delay = 0;
  c.r_ptr = 0;
  c.w_ptr = 0;
  return true;
}

bool MacSocket::connect_socket(int ch, std::uint32_t ipaddr, int port) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return false;
  }
  Channel& c = channels_[ch];
  if (c.fd < 0) {
    return false;
  }
  metrics_.connect_attempts++;

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  // The emulated device builds the address in host order out of its
  // registers (src/vm/w3100a.cpp), so the value has to be converted into the
  // network order here. This is what the Android reference does
  // (src/Android/osd_socket.cpp); the Win32 reference assigns the raw value,
  // which reverses the octets on a little endian host.
  addr.sin_addr.s_addr = htonl(ipaddr);
  addr.sin_port = htons(to_port(port));

  if (::connect(c.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
    c.connected = true;
    c.connect_pending = false;
    metrics_.connects_established++;
    if (host_ != nullptr) {
      host_->notify_socket_connected(ch);
    }
    return true;
  }
  if (errno == EINPROGRESS) {
    // The connection is in flight. The layer completes it in poll(), exactly
    // like the Android reference expects of its select/epoll state machine.
    c.connect_pending = true;
    metrics_.connects_pending++;
    return true;
  }
  metrics_.connect_failures++;
  return false;
}

void MacSocket::disconnect_socket(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  close_channel(ch);
  metrics_.disconnects++;
  // The reference reports the disconnection to the emulated device here
  // (src/win32/osd_socket.cpp, OSD::disconnect_socket).
  if (host_ != nullptr) {
    host_->notify_socket_disconnected(ch);
  }
}

bool MacSocket::listen_socket(int ch) {
  // The reference does not implement the listen mode: the emulated device is
  // always the client of the connection (src/win32/osd_socket.cpp and
  // src/Android/osd_socket.cpp both answer false).
  (void)ch;
  return false;
}

void MacSocket::send_socket_data_tcp(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  if (channels_[ch].is_tcp) {
    send_socket_data(ch);
  }
}

void MacSocket::send_socket_data_udp(int ch, std::uint32_t ipaddr, int port) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  if (channels_[ch].is_tcp) {
    return;
  }
  Channel& c = channels_[ch];
  c.udp_addr = ipaddr;
  c.udp_port = port;
  send_socket_data(ch);
}

void MacSocket::send_socket_data(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  Channel& c = channels_[ch];
  if (c.fd < 0) {
    return;
  }
  metrics_.send_calls++;

  while (true) {
    int size = 0;
    std::uint8_t* buf = (host_ != nullptr) ? host_->get_socket_send_buffer(ch, &size) : nullptr;
    if (buf == nullptr || size <= 0) {
      c.send_pending = false;
      return;
    }
    ssize_t sent = -1;
    if (c.is_tcp) {
      sent = ::send(c.fd, buf, static_cast<std::size_t>(size), 0);
    } else {
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(c.udp_addr);
      addr.sin_port = htons(to_port(c.udp_port));
      sent = ::sendto(c.fd, buf, static_cast<std::size_t>(size), 0,
                      reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    }
    if (sent < 0) {
      if (is_again(errno)) {
        // The socket buffer is full. This is not an error: the layer keeps
        // the send pending and retries it in poll(), which is the behaviour
        // of the Win32 reference (the FD_WRITE message).
        c.send_pending = true;
        metrics_.send_blocked++;
        return;
      }
      metrics_.send_failures++;
      disconnect_socket(ch);
      notify_socket_disconnected(ch);
      return;
    }
    if (sent == 0) {
      // Nothing was taken; retrying would not make progress.
      c.send_pending = false;
      return;
    }
    if (host_ != nullptr) {
      host_->inc_socket_send_buffer_ptr(ch, static_cast<int>(sent));
    }
    metrics_.bytes_sent += static_cast<std::uint64_t>(sent);
    if (!c.is_tcp) {
      metrics_.udp_datagrams_sent++;
    }
    c.send_pending = false;
  }
}

void MacSocket::recv_socket_data(int ch) {
  if (ch < 0 || ch >= socket_const::kMax) {
    return;
  }
  read_channel(ch);
}

void MacSocket::poll() {
  for (int i = 0; i < socket_const::kMax; i++) {
    Channel& c = channels_[i];
    if (c.fd < 0) {
      continue;
    }
    if (c.connect_pending) {
      check_connect(i);
      continue;
    }
    if (!c.eof) {
      read_channel(i);
    }
    if (c.send_pending && c.is_tcp) {
      // The retry of the blocked send. The reference retries it on the
      // FD_WRITE message of the window procedure.
      send_socket_data(i);
    }
  }
  update_socket();
}

bool MacSocket::open(int ch) const {
  if (ch < 0 || ch >= socket_const::kMax) {
    return false;
  }
  return channels_[ch].fd >= 0;
}

bool MacSocket::connected(int ch) const {
  if (ch < 0 || ch >= socket_const::kMax) {
    return false;
  }
  return channels_[ch].connected;
}

SocketMode MacSocket::mode(int ch) const {
  if (ch < 0 || ch >= socket_const::kMax) {
    return SocketMode::kNone;
  }
  return channels_[ch].mode;
}

std::size_t MacSocket::pending_bytes(int ch) const {
  if (ch < 0 || ch >= socket_const::kMax) {
    return 0;
  }
  return channels_[ch].w_ptr - channels_[ch].r_ptr;
}

std::vector<std::string> MacSocket::diagnostics() const {
  std::vector<std::string> lines;
  lines.push_back("send calls: " + std::to_string(metrics_.send_calls));
  lines.push_back("bytes sent: " + std::to_string(metrics_.bytes_sent));
  lines.push_back("sends blocked: " + std::to_string(metrics_.send_blocked));
  lines.push_back("send failures: " + std::to_string(metrics_.send_failures));
  lines.push_back("bytes received: " + std::to_string(metrics_.bytes_received));
  lines.push_back("receives empty: " + std::to_string(metrics_.recv_empty));
  lines.push_back("peer closed: " + std::to_string(metrics_.peer_closed));
  lines.push_back("connects established: " + std::to_string(metrics_.connects_established));
  lines.push_back("connect failures: " + std::to_string(metrics_.connect_failures));
  lines.push_back("disconnects: " + std::to_string(metrics_.disconnects));
  lines.push_back("bytes handed over: " + std::to_string(metrics_.bytes_handed_over));
  return lines;
}

void MacSocket::close_channel(int ch) {
  Channel& c = channels_[ch];
  if (c.fd >= 0) {
    ::shutdown(c.fd, SHUT_RDWR);
    ::close(c.fd);
  }
  c.fd = -1;
  c.mode = SocketMode::kNone;
  c.connected = false;
  c.connect_pending = false;
  c.eof = false;
  c.send_pending = false;
  c.r_ptr = 0;
  c.w_ptr = 0;
}

void MacSocket::check_connect(int ch) {
  Channel& c = channels_[ch];
  // The connection is still in flight as long as the socket is not writable.
  // The error of the connection can only be read when the socket became
  // writable, so the check of SO_ERROR has to wait for that moment.
  pollfd descriptor{};
  descriptor.fd = c.fd;
  descriptor.events = POLLOUT;
  descriptor.revents = 0;
  int ready = ::poll(&descriptor, 1, 0);
  if (ready <= 0) {
    return;
  }
  int error = 0;
  socklen_t length = sizeof(error);
  if (::getsockopt(c.fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0) {
    error = errno;
  }
  if (error == 0) {
    c.connect_pending = false;
    c.connected = true;
    metrics_.connects_established++;
    if (host_ != nullptr) {
      host_->notify_socket_connected(ch);
    }
    return;
  }
  c.connect_pending = false;
  metrics_.connect_failures++;
  disconnect_socket(ch);
  notify_socket_disconnected(ch);
}

void MacSocket::read_channel(int ch) {
  Channel& c = channels_[ch];
  if (c.fd < 0) {
    return;
  }
  if (c.buffer.size() != socket_const::kBufferMax) {
    c.buffer.assign(socket_const::kBufferMax, 0);
  }
  metrics_.recv_calls++;

  if (c.is_tcp) {
    std::size_t size = socket_const::kBufferMax - c.w_ptr;
    if (size == 0) {
      return;
    }
    ssize_t received = ::recv(c.fd, c.buffer.data() + c.w_ptr, size, 0);
    if (received > 0) {
      c.w_ptr += static_cast<std::size_t>(received);
      metrics_.bytes_received += static_cast<std::uint64_t>(received);
      return;
    }
    if (received == 0) {
      // The peer closed the connection. This is the FD_CLOSE of the Win32
      // reference, which reports a disconnection and nothing else.
      c.eof = true;
      metrics_.peer_closed++;
      notify_socket_disconnected(ch);
      return;
    }
    if (is_again(errno)) {
      // There is no data right now. This is not an error and not a
      // disconnection.
      metrics_.recv_empty++;
      return;
    }
    metrics_.recv_failures++;
    disconnect_socket(ch);
    notify_socket_disconnected(ch);
    return;
  }

  // The datagram path. The reference reserves the first eight bytes of the
  // buffer for the header of the datagram.
  std::size_t size = socket_const::kBufferMax - c.w_ptr;
  if (size < socket_const::kUdpHeaderSize) {
    return;
  }
  sockaddr_in addr{};
  socklen_t length = sizeof(addr);
  ssize_t received =
      ::recvfrom(c.fd, c.buffer.data() + c.w_ptr + socket_const::kUdpHeaderSize,
                 size - socket_const::kUdpHeaderSize, 0,
                 reinterpret_cast<sockaddr*>(&addr), &length);
  if (received < 0) {
    if (is_again(errno)) {
      metrics_.recv_empty++;
      return;
    }
    metrics_.recv_failures++;
    disconnect_socket(ch);
    notify_socket_disconnected(ch);
    return;
  }
  std::size_t total = static_cast<std::size_t>(received) + socket_const::kUdpHeaderSize;
  char* buf = c.buffer.data() + c.w_ptr;
  buf[0] = static_cast<char>((total >> 8) & 0xff);
  buf[1] = static_cast<char>(total & 0xff);
  // The address and the port are copied in the order of the network, which
  // is the order the reference stores them in on a little endian host.
  std::memcpy(buf + 2, &addr.sin_addr, 4);
  std::memcpy(buf + 6, &addr.sin_port, 2);
  c.w_ptr += total;
  metrics_.bytes_received += total;
  metrics_.udp_datagrams_received++;
}

bool MacSocket::set_non_blocking(int fd) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0;
}

}  // namespace neo::mac
