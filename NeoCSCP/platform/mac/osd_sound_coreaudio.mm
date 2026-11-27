#include "osd_sound_coreaudio.hpp"

#if defined(__APPLE__)

#include <AudioToolbox/AudioToolbox.h>

#include <cstring>
#include <vector>

namespace neo::mac {
namespace {

// Number of buffers the queue cycles through. Three buffers of the device
// buffer size give the queue one buffer of head room while the emulator
// thread produces the next chunk.
constexpr std::uint32_t kQueueBuffers = 3;

// OSStatus value of a successful AudioQueue call ('noErr').
constexpr OSStatus kQueueOk = 0;

neo::Status status_from_osstatus(OSStatus code, const char* detail) {
  neo::Status s;
  if (code == kQueueOk) {
    s.code = neo::Status::Ok;
    s.detail = detail;
    return s;
  }
  s.code = neo::Status::DeviceLost;
  s.detail = detail;
  s.detail += " (OSStatus ";
  s.detail += std::to_string(static_cast<long>(code));
  s.detail += ")";
  return s;
}

// AudioQueue backed device.
//
// The queue pulls from the layer through ISoundSink, so the ring buffer
// decides what is played and how underruns are handled. The callback only
// copies and never allocates.
class CoreAudioDevice final : public IAudioDevice {
 public:
  CoreAudioDevice() = default;
  ~CoreAudioDevice() override { close(); }

  void set_sink(ISoundSink* sink) override { sink_ = sink; }

  Status open(const SoundFormat& format, std::uint32_t frames_per_buffer) override {
    if (queue_ != nullptr) return status_from_osstatus(kQueueOk, "already open");
    if (sink_ == nullptr) {
      neo::Status s;
      s.code = neo::Status::InvalidArgument;
      s.detail = "sink is null";
      return s;
    }
    if (frames_per_buffer == 0) {
      neo::Status s;
      s.code = neo::Status::InvalidArgument;
      s.detail = "frames per buffer is zero";
      return s;
    }

    frames_per_buffer_ = frames_per_buffer;
    buffer_bytes_ = static_cast<std::size_t>(frames_per_buffer) * format.frame_bytes();

    AudioStreamBasicDescription asbd{};
    asbd.mSampleRate = format.sample_rate;
    asbd.mFormatID = kAudioFormatLinearPCM;
    asbd.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    asbd.mFramesPerPacket = 1;
    asbd.mChannelsPerFrame = format.channels;
    asbd.mBitsPerChannel = format.bytes_per_sample * 8;
    asbd.mBytesPerFrame = format.frame_bytes();
    asbd.mBytesPerPacket = format.frame_bytes();

    OSStatus code = AudioQueueNewOutput(&asbd, &callback, this, nullptr, nullptr, 0, &queue_);
    if (code != kQueueOk) return status_from_osstatus(code, "AudioQueueNewOutput failed");

    for (std::uint32_t i = 0; i < kQueueBuffers; ++i) {
      AudioQueueBufferRef buffer = nullptr;
      code = AudioQueueAllocateBuffer(queue_, buffer_bytes_, &buffer);
      if (code != kQueueOk) {
        close();
        return status_from_osstatus(code, "AudioQueueAllocateBuffer failed");
      }
      buffer->mAudioDataByteSize = buffer_bytes_;
      buffers_.push_back(buffer);
    }
    return status_from_osstatus(kQueueOk, "opened");
  }

  Status start() override {
    if (queue_ == nullptr) {
      neo::Status s;
      s.code = neo::Status::InvalidArgument;
      s.detail = "device is not open";
      return s;
    }
    if (running_) return status_from_osstatus(kQueueOk, "already running");
    for (AudioQueueBufferRef buffer : buffers_) {
      buffer->mAudioDataByteSize = buffer_bytes_;
    }
    OSStatus code = AudioQueueEnqueueBuffer(queue_, buffers_.front(), 0, nullptr);
    if (code != kQueueOk) return status_from_osstatus(code, "AudioQueueEnqueueBuffer failed");
    code = AudioQueueStart(queue_, nullptr);
    if (code != kQueueOk) return status_from_osstatus(code, "AudioQueueStart failed");
    running_ = true;
    return status_from_osstatus(kQueueOk, "started");
  }

  Status stop() override {
    if (queue_ == nullptr || !running_) return status_from_osstatus(kQueueOk, "not running");
    OSStatus code = AudioQueueStop(queue_, true);
    running_ = false;
    return status_from_osstatus(code, "stopped");
  }

  void close() override {
    if (queue_ == nullptr) return;
    AudioQueueStop(queue_, true);
    running_ = false;
    AudioQueueDispose(queue_, true);
    queue_ = nullptr;
    buffers_.clear();
    buffer_bytes_ = 0;
    frames_per_buffer_ = 0;
  }

  bool running() const override { return running_; }

 private:
  static void callback(void* user_data, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    (void)queue;
    auto* self = static_cast<CoreAudioDevice*>(user_data);
    if (self == nullptr || self->sink_ == nullptr || buffer == nullptr) return;

    const std::uint32_t frames = static_cast<std::uint32_t>(buffer->mAudioDataByteSize / 4u);
    auto* samples = static_cast<std::int16_t*>(buffer->mAudioData);
    // The sink fills the whole buffer; missing frames are silence.
    self->sink_->pull_sound(samples, frames);
    buffer->mAudioDataByteSize = static_cast<UInt32>(frames * 4u);
    AudioQueueEnqueueBuffer(self->queue_, buffer, 0, nullptr);
  }

  ISoundSink* sink_ = nullptr;
  AudioQueueRef queue_ = nullptr;
  std::vector<AudioQueueBufferRef> buffers_;
  std::size_t buffer_bytes_ = 0;
  std::uint32_t frames_per_buffer_ = 0;
  bool running_ = false;
};

} // namespace

std::unique_ptr<IAudioDevice> create_coreaudio_device() {
  return std::unique_ptr<IAudioDevice>(new CoreAudioDevice());
}

} // namespace neo::mac

#else

namespace neo::mac {

std::unique_ptr<IAudioDevice> create_coreaudio_device() { return nullptr; }

} // namespace neo::mac

#endif
