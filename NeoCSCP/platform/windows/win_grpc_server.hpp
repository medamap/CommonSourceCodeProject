#pragma once

// gRPC control-plane server of the Windows port (TEM-0420 slice 7).
//
// The synchronous `NeoCscpControl.Execute` service: each RPC is
// authenticated (when a token is configured), enqueued on the shared
// in-memory queue, and answered once the emulation thread has executed
// it at a frame boundary. This header stays dependency-free (no gRPC
// headers, no SDK headers) so the neutral entry point can use it; the
// implementation lives in the native `win_grpc_server.cpp`, which is a
// stub reporting "gRPC support not built" unless the CMake guard found
// the gRPC libraries (`NEOWIN_HAS_GRPC`).

#include <cstdint>
#include <memory>
#include <string>

#include "win_grpc_queue.hpp"

namespace neo::win {

struct GrpcServerOptions {
  std::string bind_address = "127.0.0.1";
  std::uint16_t port = 0;
  // Empty means no authentication (only valid on loopback; the caller
  // enforces that). Otherwise every RPC must carry metadata
  // `authorization: Bearer <token>`.
  std::string token;
};

class GrpcServer {
 public:
  virtual ~GrpcServer() = default;

  // Starts listening. Returns null with `*error` set on failure
  // (including the not-built stub). `queue` must outlive the server.
  static std::unique_ptr<GrpcServer> create(const GrpcServerOptions& options,
                                            GrpcQueue* queue,
                                            std::string* error);

  // Stops serving. Releases the queue first so no RPC waits past the
  // end of the run loop, then shuts the server down.
  virtual void shutdown() = 0;
};

}  // namespace neo::win
