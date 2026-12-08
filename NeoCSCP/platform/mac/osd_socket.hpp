#pragma once

// Mac concretization of the core's osd_socket.
//
// The layer realizes the socket part of the frozen core's OSD interface
// (src/win32/osd_socket.cpp, src/Android/osd_socket.cpp) on the Mac with
// BSD sockets. The frozen core (src/**, src/vm/**) and every .rc file are
// not touched: the layer never includes a core header. It mirrors the socket
// vocabulary of the core as constants, exactly like the sound and the console
// layer mirror the vocabulary of the core.
//
// Position in the M5 design:
//
//   * The layer is a seam implementation like osd_screen (TEM-0074),
//     osd_input (TEM-0075), osd_sound (TEM-0076), osd_console (TEM-0077) and
//     osd_midi (TEM-0078): the host owns the emulator and hands the buffers
//     of the emulated network device (the W3100A) over ISocketHost.
//   * The layer never blocks the emulation main loop. Every socket is opened
//     in non-blocking mode, so `connect`, `send` and `recv` return at once.
//     The host drives the layer with `poll()` from the main loop, the same
//     way it drives the console and the sound layer.
//   * The layer owns exactly SOCKET_MAX channels, the number the core has.
//
// Blocking discipline (the contract of this layer):
//
//   * `connect` on a non-blocking socket reports EINPROGRESS as "the connect
//     is in flight"; the layer completes it in `poll()` and reports the
//     connection to the host. This is the intent of the Android reference
//     (src/Android/osd_socket.cpp), whose comment says that the asynchronous
//     notification is to be replaced by a select/epoll based state machine.
//   * `send` that hits EAGAIN is *not* an error. The layer remembers that the
//     channel has a pending send and retries it in `poll()`. This is the
//     behaviour of the Win32 reference, where the retry is the FD_WRITE
//     message of the window procedure (src/win32/winmain.cpp).
//   * `recv` that hits EAGAIN is *not* an error and *not* a disconnection.
//     The layer simply has no data this time. The Win32 reference reaches the
//     same place, because it only calls recv when the window procedure
//     received FD_READ.
//   * A peer that closes the connection is a disconnection, and it is
//     reported the way the reference reports it: the deferred notification of
//     `notify_socket_disconnected` (the socket_delay of the reference), so
//     the host learns about it on the next `update_socket`.

#include "neo/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace neo::mac {

// The socket vocabulary of the core (src/win32/osd.h).
namespace socket_const {
// SOCKET_MAX: the number of channels the core has.
constexpr int kMax = 4;
// SOCKET_BUFFER_MAX: the size of the receive buffer of one channel.
constexpr std::size_t kBufferMax = 0x100000;
// The size of the header the reference puts in front of a UDP datagram.
constexpr std::size_t kUdpHeaderSize = 8;
}  // namespace socket_const

// The mode of one channel.
enum class SocketMode {
  kNone,  // the channel has no socket
  kTcp,   // SOCK_STREAM
  kUdp,   // SOCK_DGRAM
};

// The core side of the socket path.
//
// The interface is the network part of the core's VM class
// (src/vm/vm_template.h): the buffers of the emulated network device and the
// two notifications. The layer never calls the emulator, it asks the host for
// the buffers and reports the events.
class ISocketHost {
 public:
  virtual ~ISocketHost() = default;

  // The bytes the emulated device wants to send. `size` receives the number
  // of the available bytes. A null pointer or a size of zero means that
  // there is nothing to send.
  virtual std::uint8_t* get_socket_send_buffer(int ch, int* size) = 0;

  // The emulated device consumed `size` bytes of the send buffer.
  virtual void inc_socket_send_buffer_ptr(int ch, int size) = 0;

  // The two halves of the receive buffer of the emulated device. The
  // reference copies the first `size0` bytes into `buf0` and the rest into
  // `buf1`.
  virtual std::uint8_t* get_socket_recv_buffer0(int ch, int* size0, int* size1) = 0;
  virtual std::uint8_t* get_socket_recv_buffer1(int ch) = 0;

  // The emulated device consumed `size` bytes of its receive buffer.
  virtual void inc_socket_recv_buffer_ptr(int ch, int size) = 0;

  // The connection of the channel was established.
  virtual void notify_socket_connected(int ch) = 0;

  // The connection of the channel was closed.
  virtual void notify_socket_disconnected(int ch) = 0;
};

// Diagnostics of the socket layer.
struct SocketMetrics {
  // Sends.
  std::uint64_t send_calls = 0;      // calls of the send path
  std::uint64_t bytes_sent = 0;      // bytes that the sockets accepted
  std::uint64_t send_blocked = 0;    // sends that hit EAGAIN and are retried
  std::uint64_t send_failures = 0;   // sends that failed with a real error
  // Receives.
  std::uint64_t recv_calls = 0;      // calls of the receive path
  std::uint64_t bytes_received = 0;  // bytes that the sockets delivered
  std::uint64_t recv_empty = 0;      // receives that found no data (EAGAIN)
  std::uint64_t recv_failures = 0;   // receives that failed with a real error
  std::uint64_t peer_closed = 0;     // peers that closed the connection
  // Connection life cycle.
  std::uint64_t connect_attempts = 0;
  std::uint64_t connects_pending = 0;   // connects that were still in flight
  std::uint64_t connects_established = 0;
  std::uint64_t connect_failures = 0;
  std::uint64_t disconnects = 0;         // channels that were closed
  std::uint64_t deferred_notifications = 0;  // disconnect notifications that were delayed
  // Datagrams.
  std::uint64_t udp_datagrams_sent = 0;
  std::uint64_t udp_datagrams_received = 0;
  // Hand over to the emulated device.
  std::uint64_t bytes_handed_over = 0;  // bytes copied into the receive buffer of the device
  std::uint64_t bytes_dropped = 0;      // bytes that did not fit into the buffer of the device
};

// Mac implementation of the core's osd_socket.
//
// The method names and the semantics mirror the socket section of the core's
// OSD (src/win32/osd.h), so the emulated device (src/vm/w3100a.cpp) can
// drive this layer unchanged.
class MacSocket {
 public:
  explicit MacSocket(ISocketHost* host);
  ~MacSocket();
  MacSocket(const MacSocket&) = delete;
  MacSocket& operator=(const MacSocket&) = delete;

  // ---- OSD parity surface (src/win32/osd.h, "socket" section) ----

  // Resets the channels. The core calls it from OSD::initialize.
  void initialize_socket();

  // Closes every channel. The core calls it from OSD::release.
  void release_socket();

  // The connection of the channel is established. The core calls it when the
  // platform reports the event.
  void notify_socket_connected(int ch);

  // The connection of the channel is closed. The core calls it when the
  // platform reports the event. The notification to the emulated device is
  // delayed by one update, exactly like the socket_delay of the reference.
  void notify_socket_disconnected(int ch);

  // Hands the received bytes over to the emulated device and delivers the
  // delayed disconnect notifications. The core calls it from OSD::update.
  void update_socket();

  // Opens a stream socket on the channel.
  bool initialize_socket_tcp(int ch);

  // Opens a datagram socket on the channel.
  bool initialize_socket_udp(int ch);

  // Starts the connection of the channel. `ipaddr` is the IPv4 address in
  // host order, the way the emulated device builds it (src/vm/w3100a.cpp).
  // A connection that is still in flight is reported as a success, the
  // layer completes it in poll().
  bool connect_socket(int ch, std::uint32_t ipaddr, int port);

  // Closes the connection of the channel and reports the disconnection.
  void disconnect_socket(int ch);

  // The reference does not support the listen mode: the emulated device is
  // always the client. The layer answers the same way.
  bool listen_socket(int ch);

  // Sends the bytes of the emulated device over the stream socket.
  void send_socket_data_tcp(int ch);

  // Sends the bytes of the emulated device to the given address over the
  // datagram socket.
  void send_socket_data_udp(int ch, std::uint32_t ipaddr, int port);

  // Sends the bytes of the emulated device over the socket of the channel.
  void send_socket_data(int ch);

  // Reads the bytes that the socket has and puts them into the receive
  // buffer of the channel. It never blocks.
  void recv_socket_data(int ch);

  // ---- host side ----

  // One step of the socket loop. It completes the connections that are in
  // flight, reads the bytes that are available, retries the sends that were
  // blocked and hands the received bytes over to the emulated device.
  //
  // The step never blocks, so it can be called from the main loop of the
  // emulation without slowing it down.
  void poll();

  // True while the channel has a socket.
  bool open(int ch) const;

  // True while the connection of the channel is established.
  bool connected(int ch) const;

  // The mode of the channel.
  SocketMode mode(int ch) const;

  // The number of the bytes that wait in the receive buffer of the channel.
  std::size_t pending_bytes(int ch) const;

  // ---- diagnostics ----

  const SocketMetrics& metrics() const { return metrics_; }
  std::vector<std::string> diagnostics() const;

 private:
  // The state of one channel.
  struct Channel {
    int fd = -1;                       // the socket, -1 when there is none
    SocketMode mode = SocketMode::kNone;
    bool is_tcp = false;               // the is_tcp of the reference
    bool connected = false;            // the connection is established
    bool connect_pending = false;     // the connect is in flight
    bool eof = false;                  // the peer closed the connection
    bool send_pending = false;         // a send was blocked by EAGAIN
    int delay = 0;                     // the socket_delay of the reference
    std::uint32_t udp_addr = 0;        // the address of the last UDP send
    int udp_port = 0;                  // the port of the last UDP send
    std::vector<char> buffer;          // the receive buffer of the channel
    std::size_t r_ptr = 0;             // the read pointer of the buffer
    std::size_t w_ptr = 0;             // the write pointer of the buffer
  };

  void close_channel(int ch);
  void check_connect(int ch);
  void read_channel(int ch);
  bool set_non_blocking(int fd);

  ISocketHost* host_ = nullptr;
  Channel channels_[socket_const::kMax]{};
  SocketMetrics metrics_{};
  bool initialized_ = false;
};

}  // namespace neo::mac
