#ifndef TGCALLS_DELTA_CALL_ENGINE_H
#define TGCALLS_DELTA_CALL_ENGINE_H

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rtc {
template <typename VideoFrameT>
class VideoSinkInterface;
} // namespace rtc

namespace webrtc {
class AudioDeviceModule;
class TaskQueueFactory;
class VideoFrame;
template <class T>
class scoped_refptr;
} // namespace webrtc

namespace tgcalls {

struct DeltaIceServer {
	std::vector<std::string> urls;
	std::string username;
	std::string credential;
};

struct DeltaCallEngineConfig {
	std::vector<DeltaIceServer> iceServers;
	bool startWithVideo = false;
	bool forceRelay = false;
	std::string cameraDeviceId;
	std::function<webrtc::scoped_refptr<webrtc::AudioDeviceModule>(webrtc::TaskQueueFactory*)> createAudioDeviceModule;

	std::function<void(std::string sdp)> onLocalSdpReady;
	std::function<void()> onConnected;
	std::function<void(std::string error)> onFailed;
	std::function<void(bool audioEnabled, bool videoEnabled)> onRemoteMutedState;
	std::function<void(bool isRelayUsed)> onRelayStateChanged;
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> localVideoSink;
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> remoteVideoSink;
	std::function<void(int width, int height, std::vector<uint8_t> argb)> onLocalVideoFrame;
	std::function<void(int width, int height, std::vector<uint8_t> argb)> onRemoteVideoFrame;
};

class DeltaCallEngine final {
public:
	explicit DeltaCallEngine(DeltaCallEngineConfig config);
	~DeltaCallEngine();

	void startOutgoing();
	void startIncoming(const std::string &remoteOfferSdp);
	void setRemoteAnswer(const std::string &remoteAnswerSdp);

	void setAudioEnabled(bool enabled);
	void setVideoEnabled(bool enabled);
	void switchCamera(const std::string &deviceId);
	void stop();

private:
	struct Impl;
	std::shared_ptr<Impl> _impl;
};

} // namespace tgcalls

#endif // TGCALLS_DELTA_CALL_ENGINE_H
