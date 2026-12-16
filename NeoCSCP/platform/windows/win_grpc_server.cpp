// gRPC control-plane server of the Windows port (TEM-0420 slice 7).
// See win_grpc_server.hpp for the contract.
//
// A native translation unit: it includes the gRPC headers (which need
// the real Win32 target) and never any core header.

#include "win_grpc_server.hpp"

#include <atomic>
#include <cstdio>
#include <string>
#include <utility>

#ifdef NEOWIN_HAS_GRPC

#include <grpcpp/grpcpp.h>

#include "neocscp_control.grpc.pb.h"

namespace neo::win {
namespace {

std::string next_grpc_request_id() {
  static std::atomic<std::uint64_t> counter{1};
  const std::uint64_t n = counter.fetch_add(1, std::memory_order_relaxed);
  return "grpc-" + std::to_string(n);
}

class ControlServiceImpl final
    : public neocscp::control::v1::NeoCscpControl::Service {
 public:
  ControlServiceImpl(GrpcQueue* queue, std::string token)
      : queue_(queue), token_(std::move(token)) {}

  grpc::Status Execute(grpc::ServerContext* context,
                       const neocscp::control::v1::ExecuteRequest* request,
                       neocscp::control::v1::ExecuteResponse* response) override {
    if (request == nullptr || response == nullptr) {
      return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                          "missing request or response");
    }
    if (!token_.empty()) {
      const std::string want = "Bearer " + token_;
      bool authorized = false;
      if (context != nullptr) {
        for (const auto& entry : context->client_metadata()) {
          const std::string key(entry.first.data(), entry.first.length());
          if (key != "authorization") continue;
          const std::string value(entry.second.data(), entry.second.length());
          if (value == want) {
            authorized = true;
            break;
          }
        }
      }
      if (!authorized) {
        return grpc::Status(grpc::StatusCode::UNAUTHENTICATED,
                            "missing or invalid bearer token");
      }
    }
    if (queue_ == nullptr) {
      return grpc::Status(grpc::StatusCode::UNAVAILABLE,
                          "the command queue is gone");
    }
    std::shared_ptr<GrpcPending> pending(new GrpcPending());
    pending->command = request->command();
    pending->payload_json = request->payload_json();
    pending->request_id = next_grpc_request_id();
    queue_->push(pending);
    pending->wait_for_reply();
    if (pending->queue_shutdown) {
      return grpc::Status(grpc::StatusCode::UNAVAILABLE,
                          "the server is shutting down");
    }
    response->set_status(pending->status_name);
    response->set_payload_json(pending->reply_payload_json);
    return grpc::Status::OK;
  }

 private:
  GrpcQueue* queue_;
  const std::string token_;
};

class GrpcServerImpl final : public GrpcServer {
 public:
  GrpcServerImpl(std::unique_ptr<grpc::Server> server,
                 std::unique_ptr<ControlServiceImpl> service, GrpcQueue* queue)
      : server_(std::move(server)),
        service_(std::move(service)),
        queue_(queue) {}

  void shutdown() override {
    if (queue_ != nullptr) queue_->shutdown();
    if (server_ != nullptr) server_->Shutdown();
  }

 private:
  // The service must outlive the server (`RegisterService` borrows it),
  // so it is declared after it (members die in reverse order).
  std::unique_ptr<grpc::Server> server_;
  std::unique_ptr<ControlServiceImpl> service_;
  GrpcQueue* queue_;
};

}  // namespace

std::unique_ptr<GrpcServer> GrpcServer::create(
    const GrpcServerOptions& options, GrpcQueue* queue, std::string* error) {
  if (queue == nullptr) {
    if (error != nullptr) *error = "the command queue is null";
    return nullptr;
  }
  if (options.port == 0) {
    if (error != nullptr) *error = "the gRPC port is 0";
    return nullptr;
  }
  const std::string endpoint = options.bind_address + ":" +
                               std::to_string(options.port);
  std::unique_ptr<ControlServiceImpl> service(
      new ControlServiceImpl(queue, options.token));
  grpc::ServerBuilder builder;
  int bound_port = 0;
  builder.AddListeningPort(endpoint, grpc::InsecureServerCredentials(),
                           &bound_port);
  builder.RegisterService(service.get());
  std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
  if (server == nullptr || bound_port == 0) {
    if (error != nullptr) {
      *error = "failed to listen on " + endpoint +
               " (address in use or not local?)";
    }
    return nullptr;
  }
  return std::unique_ptr<GrpcServer>(
      new GrpcServerImpl(std::move(server), std::move(service), queue));
}

}  // namespace neo::win

#else  // !NEOWIN_HAS_GRPC

namespace neo::win {

std::unique_ptr<GrpcServer> GrpcServer::create(const GrpcServerOptions& options,
                                               GrpcQueue* queue,
                                               std::string* error) {
  (void)options;
  (void)queue;
  if (error != nullptr) *error = "gRPC support not built";
  return nullptr;
}

}  // namespace neo::win

#endif  // NEOWIN_HAS_GRPC
