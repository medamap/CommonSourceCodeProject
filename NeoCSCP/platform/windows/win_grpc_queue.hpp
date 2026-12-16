#pragma once

// In-memory gRPC request queue of the Windows port (TEM-0420 slice 7).
//
// Commands run at frame boundaries with the mailbox semantics: the gRPC
// server threads only enqueue received RPCs here, and the emulation
// thread drains the queue from its poll step, executes each command
// through `dispatch_command`, and hands the reply back to the waiting
// RPC. This header is dependency-free (standard C++ only) so both the
// neutral entry point and the native server translation unit share it,
// with or without the gRPC libraries linked in.

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace neo::win {

// One RPC waiting for its frame-boundary execution. The server thread
// fills the inputs, pushes the item, then waits; the poll thread fills
// the outputs via `fulfill` (or the queue marks it shut down).
struct GrpcPending {
  std::string command;
  std::string payload_json;
  std::string request_id;

  std::string status_name;
  std::string reply_payload_json;
  bool done = false;
  bool queue_shutdown = false;
  std::mutex mutex;
  std::condition_variable done_cv;

  void wait_for_reply() {
    std::unique_lock<std::mutex> lock(mutex);
    done_cv.wait(lock, [this] { return done; });
  }

  void fulfill(const std::string& status, const std::string& payload_json) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      status_name = status;
      reply_payload_json = payload_json;
      done = true;
    }
    done_cv.notify_one();
  }

  void mark_queue_shutdown() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      queue_shutdown = true;
      done = true;
    }
    done_cv.notify_one();
  }
};

class GrpcQueue {
 public:
  GrpcQueue() = default;
  GrpcQueue(const GrpcQueue&) = delete;
  GrpcQueue& operator=(const GrpcQueue&) = delete;

  // Enqueues a received RPC. A push after `shutdown()` is immediately
  // released as shut down so no server thread ever blocks forever.
  void push(const std::shared_ptr<GrpcPending>& pending) {
    if (pending == nullptr) return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (shutting_down_) {
        pending->mark_queue_shutdown();
        return;
      }
      queue_.push_back(pending);
    }
  }

  // Moves all queued RPCs out (non-blocking). Called on the emulation
  // thread next to the spool poll.
  void drain(std::vector<std::shared_ptr<GrpcPending>>* out) {
    if (out == nullptr) return;
    std::lock_guard<std::mutex> lock(mutex_);
    while (!queue_.empty()) {
      out->push_back(queue_.front());
      queue_.pop_front();
    }
  }

  // Releases every queued RPC and fails fast every later push. Called
  // once the run loop has exited, before the gRPC server shuts down,
  // so `Server::Shutdown()` never waits on an RPC the poll side will
  // no longer drain.
  void shutdown() {
    std::vector<std::shared_ptr<GrpcPending>> rest;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      shutting_down_ = true;
      while (!queue_.empty()) {
        rest.push_back(queue_.front());
        queue_.pop_front();
      }
    }
    for (const auto& pending : rest) {
      if (pending != nullptr) pending->mark_queue_shutdown();
    }
  }

 private:
  std::mutex mutex_;
  std::deque<std::shared_ptr<GrpcPending>> queue_;
  bool shutting_down_ = false;
};

}  // namespace neo::win
