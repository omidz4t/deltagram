#include "DeltaCallEngine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>

#include "api/audio_codecs/audio_decoder_factory_template.h"
#include "api/audio_codecs/audio_encoder_factory_template.h"
#include "api/audio_codecs/opus/audio_decoder_opus.h"
#include "api/audio_codecs/opus/audio_encoder_opus.h"
#include "api/create_peerconnection_factory.h"
#include "api/data_channel_interface.h"
#include "api/enable_media.h"
#include "api/jsep.h"
#include "api/jsep_ice_candidate.h"
#include "api/media_stream_interface.h"
#include "api/peer_connection_interface.h"
#include "api/rtc_event_log/rtc_event_log_factory.h"
#include "api/rtp_transceiver_interface.h"
#include "api/stats/rtc_stats_report.h"
#include "api/stats/rtcstats_objects.h"
#include "api/task_queue/default_task_queue_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "modules/audio_device/include/audio_device.h"
#include "modules/audio_processing/include/audio_processing.h"
#include "third-party/json11.hpp"
#include "libyuv.h"

#include "StaticThreads.h"
#include "DeltaLazyCapturer.h"
#include "VideoCaptureInterface.h"
#include "VideoCapturerInterface.h"
#include "platform/PlatformInterface.h"

namespace tgcalls {
namespace {

class ArgbVideoSink final : public rtc::VideoSinkInterface<webrtc::VideoFrame> {
public:
	using Callback = std::function<void(int, int, std::vector<uint8_t>)>;

	explicit ArgbVideoSink(Callback cb) : _cb(std::move(cb)) {}

	void OnFrame(const webrtc::VideoFrame &frame) override {
		if (!_cb) {
			return;
		}
		const auto buffer = frame.video_frame_buffer();
		if (!buffer) {
			return;
		}
		const auto i420 = buffer->ToI420();
		if (!i420) {
			return;
		}
		const int w = i420->width();
		const int h = i420->height();
		if (w <= 0 || h <= 0) {
			return;
		}
		std::vector<uint8_t> argb(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
		libyuv::I420ToARGB(
			i420->DataY(), i420->StrideY(),
			i420->DataU(), i420->StrideU(),
			i420->DataV(), i420->StrideV(),
			argb.data(), w * 4,
			w, h);
		_cb(w, h, std::move(argb));
	}

private:
	Callback _cb;
};

class CreateSdpObserver : public webrtc::CreateSessionDescriptionObserver {
public:
	using Callback = std::function<void(std::unique_ptr<webrtc::SessionDescriptionInterface>, std::string)>;
	explicit CreateSdpObserver(Callback cb) : _cb(std::move(cb)) {}

	void OnSuccess(webrtc::SessionDescriptionInterface *desc) override {
		std::unique_ptr<webrtc::SessionDescriptionInterface> owned(desc);
		if (_cb) {
			_cb(std::move(owned), {});
		}
	}
	void OnFailure(webrtc::RTCError error) override {
		if (_cb) {
			_cb(nullptr, error.message());
		}
	}

private:
	Callback _cb;
};

class SetSdpObserver
	: public webrtc::SetLocalDescriptionObserverInterface
	, public webrtc::SetRemoteDescriptionObserverInterface {
public:
	using Callback = std::function<void(std::string)>;
	explicit SetSdpObserver(Callback cb) : _cb(std::move(cb)) {}

	void OnSetLocalDescriptionComplete(webrtc::RTCError error) override {
		if (_cb) {
			_cb(error.ok() ? std::string() : std::string(error.message()));
		}
	}
	void OnSetRemoteDescriptionComplete(webrtc::RTCError error) override {
		if (_cb) {
			_cb(error.ok() ? std::string() : std::string(error.message()));
		}
	}

private:
	Callback _cb;
};

class RelayStatsObserver : public webrtc::RTCStatsCollectorCallback {
public:
	explicit RelayStatsObserver(
		std::function<void(const webrtc::scoped_refptr<const webrtc::RTCStatsReport> &)> cb)
	: _cb(std::move(cb)) {
	}
	void OnStatsDelivered(
			const webrtc::scoped_refptr<const webrtc::RTCStatsReport> &report) override {
		if (_cb) {
			_cb(report);
		}
	}
private:
	std::function<void(const webrtc::scoped_refptr<const webrtc::RTCStatsReport> &)> _cb;
};

} // namespace

struct DeltaCallEngine::Impl final
	: public std::enable_shared_from_this<DeltaCallEngine::Impl>
	, public webrtc::PeerConnectionObserver
	, public webrtc::DataChannelObserver {

	explicit Impl(DeltaCallEngineConfig cfg)
	: config(std::move(cfg))
	, threads(StaticThreads::getThreads())
	, videoEnabled(config.startWithVideo) {
	}

	DeltaCallEngineConfig config;
	std::shared_ptr<Threads> threads;

	std::unique_ptr<webrtc::TaskQueueFactory> taskQueueFactory;
	webrtc::scoped_refptr<webrtc::AudioDeviceModule> audioDeviceModule;
	webrtc::scoped_refptr<webrtc::AudioProcessing> audioProcessing;
	webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory;
	webrtc::scoped_refptr<webrtc::PeerConnectionInterface> pc;

	webrtc::scoped_refptr<webrtc::AudioTrackInterface> localAudioTrack;
	webrtc::scoped_refptr<webrtc::VideoTrackInterface> localVideoTrack;
	webrtc::scoped_refptr<webrtc::VideoTrackInterface> remoteVideoTrack;
	webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> videoSource;
	std::unique_ptr<DeltaLazyCapturer<VideoCapturerInterface>> camera;
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> localSink;
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> remoteSink;

	webrtc::scoped_refptr<webrtc::DataChannelInterface> iceChannel;
	webrtc::scoped_refptr<webrtc::DataChannelInterface> mutedChannel;
	std::vector<std::string> iceBuffer;

	bool audioEnabled = true;
	bool videoEnabled = false;
	bool stopped = false;
	bool connectedEmitted = false;
	bool hasRelayState = false;
	bool lastRelayUsed = false;
	bool localSdpSent = false;
	bool waitingForIce = false;
	bool srflxTimerArmed = false;
	std::string fallbackSdp;

	void ensurePeerConnection() {
		if (pc || stopped) {
			return;
		}
		taskQueueFactory = webrtc::CreateDefaultTaskQueueFactory();
		threads->getWorkerThread()->BlockingCall([&] {
			if (config.createAudioDeviceModule) {
				audioDeviceModule = config.createAudioDeviceModule(taskQueueFactory.get());
			}
			if (!audioDeviceModule) {
				audioDeviceModule = webrtc::AudioDeviceModule::Create(
					webrtc::AudioDeviceModule::kPlatformDefaultAudio,
					taskQueueFactory.get());
			}
		});

		webrtc::PeerConnectionFactoryDependencies deps;
		deps.network_thread = threads->getNetworkThread();
		deps.signaling_thread = threads->getMediaThread();
		deps.worker_thread = threads->getWorkerThread();
		deps.task_queue_factory = webrtc::CreateDefaultTaskQueueFactory();
		deps.network_monitor_factory = PlatformInterface::SharedInstance()->createNetworkMonitorFactory();
		deps.adm = audioDeviceModule;

		webrtc::AudioProcessingBuilder apmBuilder;
		audioProcessing = apmBuilder.Create();
		deps.audio_processing = audioProcessing;
		deps.audio_encoder_factory = webrtc::CreateAudioEncoderFactory<webrtc::AudioEncoderOpus>();
		deps.audio_decoder_factory = webrtc::CreateAudioDecoderFactory<webrtc::AudioDecoderOpus>();
		deps.video_encoder_factory = PlatformInterface::SharedInstance()->makeVideoEncoderFactory(true);
		deps.video_decoder_factory = PlatformInterface::SharedInstance()->makeVideoDecoderFactory();
		webrtc::EnableMedia(deps);
		deps.event_log_factory = std::make_unique<webrtc::RtcEventLogFactory>(deps.task_queue_factory.get());

		factory = webrtc::CreateModularPeerConnectionFactory(std::move(deps));
		if (!factory) {
			emitFailed("Failed to create WebRTC PeerConnectionFactory");
			return;
		}

		webrtc::PeerConnectionInterface::RTCConfiguration rtcConfig;
		rtcConfig.type = config.forceRelay
			? webrtc::PeerConnectionInterface::IceTransportsType::kRelay
			: webrtc::PeerConnectionInterface::IceTransportsType::kAll;
		rtcConfig.sdp_semantics = webrtc::SdpSemantics::kUnifiedPlan;
		rtcConfig.bundle_policy = webrtc::PeerConnectionInterface::kBundlePolicyMaxBundle;
		rtcConfig.rtcp_mux_policy = webrtc::PeerConnectionInterface::RtcpMuxPolicy::kRtcpMuxPolicyRequire;
		rtcConfig.ice_candidate_pool_size = 1;
		for (const auto &s : config.iceServers) {
			webrtc::PeerConnectionInterface::IceServer server;
			server.urls = s.urls;
			server.username = s.username;
			server.password = s.credential;
			rtcConfig.servers.push_back(std::move(server));
		}

		webrtc::PeerConnectionDependencies pcDeps(this);
		auto pcOrError = factory->CreatePeerConnectionOrError(rtcConfig, std::move(pcDeps));
		if (!pcOrError.ok()) {
			emitFailed(std::string("CreatePeerConnection failed: ") + pcOrError.error().message());
			return;
		}
		pc = pcOrError.MoveValue();

		// Negotiated data channels matching madchat / Delta Chat WebRTC spec
		webrtc::DataChannelInit iceInit;
		iceInit.negotiated = true;
		iceInit.id = 1;
		if (auto dc = pc->CreateDataChannelOrError("iceTrickling", &iceInit); dc.ok()) {
			iceChannel = dc.MoveValue();
			iceChannel->RegisterObserver(this);
		}

		webrtc::DataChannelInit mutedInit;
		mutedInit.negotiated = true;
		mutedInit.id = 3;
		if (auto dc = pc->CreateDataChannelOrError("mutedState", &mutedInit); dc.ok()) {
			mutedChannel = dc.MoveValue();
			mutedChannel->RegisterObserver(this);
		}

		// Create local audio & video tracks (attached via AddTransceiver for outgoing,
		// or via AddTrack after SetRemoteDescription for incoming so offer transceivers
		// are reused cleanly per RFC 8829 / calls-webapp).
		cricket::AudioOptions audioOpts;
		auto audioSource = factory->CreateAudioSource(audioOpts);
		localAudioTrack = factory->CreateAudioTrack("audio0", audioSource.get());
		if (localAudioTrack) {
			localAudioTrack->set_enabled(audioEnabled);
		}

		if (config.localVideoSink) {
			localSink = config.localVideoSink;
		} else if (config.onLocalVideoFrame) {
			localSink = std::make_shared<ArgbVideoSink>(config.onLocalVideoFrame);
		}

		// The track is always negotiated, so video can be turned on later. The
		// source behind it opens no camera, only a capturer does.
		videoSource = PlatformInterface::SharedInstance()->makeVideoSource(
			threads->getMediaThread(),
			threads->getWorkerThread());
		if (videoSource) {
			localVideoTrack = factory->CreateVideoTrack(videoSource, "video0");
			if (localVideoTrack) {
				localVideoTrack->set_enabled(videoEnabled);
			}
			camera = std::make_unique<DeltaLazyCapturer<VideoCapturerInterface>>(
				config.cameraDeviceId,
				[this](const std::string &deviceId) {
					return openCapturer(deviceId);
				},
				[]([[maybe_unused]] VideoCapturerInterface &capturer) {
#ifndef WEBRTC_MAC
					// Here the output is added to the source, which lives on.
					capturer.setUncroppedOutput(nullptr);
#endif // !WEBRTC_MAC
					// Destroying the capturer stops the camera. Pausing it first
					// would race with the frames that are still coming.
				});
			camera->setEnabled(videoEnabled);
		}
	}

	std::unique_ptr<VideoCapturerInterface> openCapturer(const std::string &deviceId) {
		// The callbacks may be called after the capturer is gone, and macOS
		// calls them without checking that there are any.
		auto resolution = std::pair<int, int>();
		auto result = PlatformInterface::SharedInstance()->makeVideoCapturer(
			videoSource,
			deviceId,
			[](VideoState) {},
			[](PlatformCaptureInfo) {},
			nullptr,
			resolution);
		if (result) {
			result->setUncroppedOutput(localSink);
			result->setState(VideoState::Active);
		}
		return result;
	}

	void attachOutgoingTransceivers() {
		if (!pc) {
			return;
		}
		webrtc::RtpTransceiverInit audioInit;
		audioInit.direction = webrtc::RtpTransceiverDirection::kSendRecv;
		audioInit.stream_ids = { "delta_stream" };
		if (localAudioTrack) {
			pc->AddTransceiver(localAudioTrack, audioInit);
		} else {
			pc->AddTransceiver(cricket::MediaType::MEDIA_TYPE_AUDIO, audioInit);
		}

		webrtc::RtpTransceiverInit videoInit;
		videoInit.direction = webrtc::RtpTransceiverDirection::kSendRecv;
		videoInit.stream_ids = { "delta_stream" };
		if (localVideoTrack) {
			pc->AddTransceiver(localVideoTrack, videoInit);
		} else {
			pc->AddTransceiver(cricket::MediaType::MEDIA_TYPE_VIDEO, videoInit);
		}
	}

	void attachIncomingTracks() {
		if (!pc) {
			return;
		}
		bool attachedAudio = false;
		bool attachedVideo = false;
		for (const auto &transceiver : pc->GetTransceivers()) {
			if (!transceiver || !transceiver->sender()) {
				continue;
			}
			const auto kind = transceiver->media_type();
			if (kind == cricket::MediaType::MEDIA_TYPE_AUDIO && !attachedAudio) {
				if (localAudioTrack) {
					transceiver->sender()->SetTrack(localAudioTrack.get());
					transceiver->sender()->SetStreams({ "delta_stream" });
				}
				transceiver->SetDirectionWithError(
					webrtc::RtpTransceiverDirection::kSendRecv);
				attachedAudio = true;
			} else if (kind == cricket::MediaType::MEDIA_TYPE_VIDEO && !attachedVideo) {
				if (localVideoTrack) {
					transceiver->sender()->SetTrack(localVideoTrack.get());
					transceiver->sender()->SetStreams({ "delta_stream" });
				}
				transceiver->SetDirectionWithError(
					webrtc::RtpTransceiverDirection::kSendRecv);
				attachedVideo = true;
			}
		}
	}

	void beginGatherGate(const std::string &sdp) {
		fallbackSdp = sdp;
		waitingForIce = true;
		auto weak = weak_from_this();
		threads->getMediaThread()->PostDelayedTask(
			[weak] {
				if (const auto self = weak.lock()) {
					self->flushLocalSdpIfReady();
				}
			},
			webrtc::TimeDelta::Seconds(3));
	}

	void flushLocalSdpIfReady() {
		if (stopped || localSdpSent || !waitingForIce || !pc) {
			return;
		}
		localSdpSent = true;
		waitingForIce = false;
		std::string sdp = fallbackSdp;
		if (const auto *local = pc->local_description()) {
			std::string full;
			if (local->ToString(&full) && !full.empty()) {
				sdp = std::move(full);
			}
		}
		if (config.onLocalSdpReady) {
			config.onLocalSdpReady(std::move(sdp));
		}
	}

	void sendMutedState() {
		if (stopped || !mutedChannel || mutedChannel->state() != webrtc::DataChannelInterface::kOpen) {
			return;
		}
		json11::Json payload = json11::Json::object{
			{ "audioEnabled", audioEnabled },
			{ "videoEnabled", videoEnabled },
		};
		mutedChannel->Send(webrtc::DataBuffer(payload.dump()));
	}

	void emitFailed(const std::string &err) {
		if (stopped) {
			return;
		}
		if (config.onFailed) {
			config.onFailed(err);
		}
	}

	void shutdownOnMediaThread() {
		if (stopped) {
			return;
		}
		stopped = true;
		waitingForIce = false;
		if (remoteVideoTrack && remoteSink) {
			remoteVideoTrack->RemoveSink(remoteSink.get());
		}
		remoteVideoTrack = nullptr;
		remoteSink = nullptr;
		camera = nullptr;
		localSink = nullptr;
		if (iceChannel) {
			iceChannel->UnregisterObserver();
			iceChannel->Close();
			iceChannel = nullptr;
		}
		if (mutedChannel) {
			mutedChannel->UnregisterObserver();
			mutedChannel->Close();
			mutedChannel = nullptr;
		}
		iceBuffer.clear();
		localAudioTrack = nullptr;
		localVideoTrack = nullptr;
		videoSource = nullptr;
		if (pc) {
			pc->Close();
			pc = nullptr;
		}
		factory = nullptr;
		audioProcessing = nullptr;
		threads->getWorkerThread()->BlockingCall([&] {
			audioDeviceModule = nullptr;
		});
		taskQueueFactory = nullptr;
	}

	// PeerConnectionObserver
	void OnSignalingChange(webrtc::PeerConnectionInterface::SignalingState) override {}
	void OnDataChannel(webrtc::scoped_refptr<webrtc::DataChannelInterface>) override {}
	void OnIceGatheringChange(webrtc::PeerConnectionInterface::IceGatheringState newState) override {
		if (newState == webrtc::PeerConnectionInterface::kIceGatheringComplete) {
			flushLocalSdpIfReady();
		}
	}
	void scheduleRelayStatsPoll(int delayMs) {
		if (stopped || !pc) {
			return;
		}
		auto weak = weak_from_this();
		threads->getMediaThread()->PostDelayedTask(
			[weak] {
				const auto self = weak.lock();
				if (!self || self->stopped || !self->pc) {
					return;
				}
				auto obs = rtc::make_ref_counted<RelayStatsObserver>(
					[weak](const webrtc::scoped_refptr<const webrtc::RTCStatsReport> &report) {
						const auto s = weak.lock();
						if (!s || s->stopped || !report) {
							return;
						}
						std::string selectedPairId;
						for (const auto *t : report->GetStatsOfType<webrtc::RTCTransportStats>()) {
							if (t->selected_candidate_pair_id.has_value()) {
								selectedPairId = *t->selected_candidate_pair_id;
							}
						}
						const auto candType = [&](const std::string &id) -> std::string {
							for (const auto *c : report->GetStatsOfType<webrtc::RTCLocalIceCandidateStats>()) {
								if (c->id() == id && c->candidate_type.has_value()) {
									return *c->candidate_type;
								}
							}
							for (const auto *c : report->GetStatsOfType<webrtc::RTCRemoteIceCandidateStats>()) {
								if (c->id() == id && c->candidate_type.has_value()) {
									return *c->candidate_type;
								}
							}
							return {};
						};
						for (const auto *pair : report->GetStatsOfType<webrtc::RTCIceCandidatePairStats>()) {
							const bool selected = (!selectedPairId.empty() && pair->id() == selectedPairId)
								|| (selectedPairId.empty() && pair->nominated.value_or(false));
							if (!selected) {
								continue;
							}
							const auto localType = pair->local_candidate_id.has_value()
								? candType(*pair->local_candidate_id)
								: std::string();
							const auto remoteType = pair->remote_candidate_id.has_value()
								? candType(*pair->remote_candidate_id)
								: std::string();
							if (!localType.empty() || !remoteType.empty()) {
								const bool relay = (localType == "relay" || remoteType == "relay");
								if (!s->hasRelayState || s->lastRelayUsed != relay) {
									s->hasRelayState = true;
									s->lastRelayUsed = relay;
									if (s->config.onRelayStateChanged) {
										s->config.onRelayStateChanged(relay);
									}
								}
							}
							break;
						}
						s->scheduleRelayStatsPoll(3000);
					});
				self->pc->GetStats(obs.get());
			},
			webrtc::TimeDelta::Millis(delayMs));
	}

	void markConnectedOnce() {
		if (stopped || connectedEmitted) {
			return;
		}
		connectedEmitted = true;
		sendMutedState();
		if (config.onConnected) {
			config.onConnected();
		}
		scheduleRelayStatsPoll(500);
	}

	void OnIceConnectionChange(webrtc::PeerConnectionInterface::IceConnectionState newState) override {
		if (stopped) {
			return;
		}
		if (newState == webrtc::PeerConnectionInterface::kIceConnectionConnected
			|| newState == webrtc::PeerConnectionInterface::kIceConnectionCompleted) {
			markConnectedOnce();
		} else if (newState == webrtc::PeerConnectionInterface::kIceConnectionFailed) {
			emitFailed("WebRTC ICE connection failed");
		}
	}

	void OnConnectionChange(webrtc::PeerConnectionInterface::PeerConnectionState newState) override {
		if (stopped) {
			return;
		}
		if (newState == webrtc::PeerConnectionInterface::PeerConnectionState::kConnected) {
			markConnectedOnce();
		} else if (newState == webrtc::PeerConnectionInterface::PeerConnectionState::kFailed) {
			emitFailed("WebRTC connection failed");
		}
	}
	void OnIceCandidate(const webrtc::IceCandidateInterface *candidate) override {
		if (stopped || !candidate) {
			return;
		}
		std::string candSdp;
		if (!candidate->ToString(&candSdp)) {
			return;
		}
		if (waitingForIce && !localSdpSent) {
			if (candSdp.find("typ relay") != std::string::npos) {
				flushLocalSdpIfReady();
			} else if (candSdp.find("typ srflx") != std::string::npos && !srflxTimerArmed) {
				srflxTimerArmed = true;
				auto weak = weak_from_this();
				threads->getMediaThread()->PostDelayedTask(
					[weak] {
						if (const auto self = weak.lock()) {
							self->flushLocalSdpIfReady();
						}
					},
					webrtc::TimeDelta::Millis(150));
			}
		}
		json11::Json payload = json11::Json::object{
			{ "sdp", candSdp },
			{ "candidate", candSdp },
			{ "sdpMid", candidate->sdp_mid() },
			{ "sdpMLineIndex", candidate->sdp_mline_index() },
		};
		const auto dumped = payload.dump();
		if (iceChannel && iceChannel->state() == webrtc::DataChannelInterface::kOpen) {
			iceChannel->Send(webrtc::DataBuffer(dumped));
		} else {
			iceBuffer.push_back(dumped);
		}
	}
	void OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) override {
		if (stopped || !transceiver || !transceiver->receiver()) {
			return;
		}
		auto track = transceiver->receiver()->track();
		if (!track || track->kind() != webrtc::MediaStreamTrackInterface::kVideoKind) {
			return;
		}
		auto *videoTrack = static_cast<webrtc::VideoTrackInterface*>(track.get());
		if (remoteVideoTrack && remoteSink) {
			remoteVideoTrack->RemoveSink(remoteSink.get());
		}
		remoteVideoTrack = webrtc::scoped_refptr<webrtc::VideoTrackInterface>(videoTrack);
		if (config.remoteVideoSink) {
			remoteSink = config.remoteVideoSink;
			remoteVideoTrack->AddOrUpdateSink(remoteSink.get(), rtc::VideoSinkWants());
		} else if (config.onRemoteVideoFrame) {
			remoteSink = std::make_shared<ArgbVideoSink>(config.onRemoteVideoFrame);
			remoteVideoTrack->AddOrUpdateSink(remoteSink.get(), rtc::VideoSinkWants());
		}
	}

	// DataChannelObserver
	void OnStateChange() override {
		if (stopped) {
			return;
		}
		if (iceChannel && iceChannel->state() == webrtc::DataChannelInterface::kOpen && !iceBuffer.empty()) {
			for (const auto &msg : iceBuffer) {
				iceChannel->Send(webrtc::DataBuffer(msg));
			}
			iceBuffer.clear();
		}
		if (mutedChannel && mutedChannel->state() == webrtc::DataChannelInterface::kOpen) {
			sendMutedState();
		}
	}
	void OnMessage(const webrtc::DataBuffer &buffer) override {
		if (stopped || buffer.binary) {
			return;
		}
		std::string str(buffer.data.data<char>(), buffer.data.size());
		std::string parseErr;
		const auto json = json11::Json::parse(str, parseErr);
		if (!parseErr.empty() || !json.is_object()) {
			return;
		}
		if (json["audioEnabled"].is_bool() || json["videoEnabled"].is_bool()) {
			const bool remoteAudio = json["audioEnabled"].is_bool() ? json["audioEnabled"].bool_value() : true;
			const bool remoteVideo = json["videoEnabled"].is_bool() ? json["videoEnabled"].bool_value() : false;
			if (config.onRemoteMutedState) {
				config.onRemoteMutedState(remoteAudio, remoteVideo);
			}
			return;
		}
		const auto sdpVal = json["sdp"].is_string()
			? json["sdp"].string_value()
			: (json["candidate"].is_string() ? json["candidate"].string_value() : std::string());
		if (!sdpVal.empty() && pc) {
			const auto mid = json["sdpMid"].is_string() ? json["sdpMid"].string_value() : std::string();
			const int mline = json["sdpMLineIndex"].is_number() ? json["sdpMLineIndex"].int_value() : 0;
			webrtc::SdpParseError sdpErr;
			std::unique_ptr<webrtc::IceCandidateInterface> cand(
				webrtc::CreateIceCandidate(mid, mline, sdpVal, &sdpErr));
			if (cand) {
				pc->AddIceCandidate(std::move(cand), [](webrtc::RTCError) {});
			}
		}
	}
};

DeltaCallEngine::DeltaCallEngine(DeltaCallEngineConfig config)
: _impl(std::make_shared<Impl>(std::move(config))) {
}

DeltaCallEngine::~DeltaCallEngine() {
	stop();
}

void DeltaCallEngine::startOutgoing() {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl] {
		if (impl->stopped) {
			return;
		}
		impl->ensurePeerConnection();
		if (!impl->pc || impl->stopped) {
			return;
		}
		impl->attachOutgoingTransceivers();
		auto weak = impl->weak_from_this();
		auto observer = rtc::make_ref_counted<CreateSdpObserver>(
			[weak](std::unique_ptr<webrtc::SessionDescriptionInterface> desc, std::string err) {
				const auto self = weak.lock();
				if (!self || self->stopped || !self->pc) {
					return;
				}
				if (!desc) {
					self->emitFailed("CreateOffer failed: " + err);
					return;
				}
				std::string sdp;
				desc->ToString(&sdp);
				auto setObs = rtc::make_ref_counted<SetSdpObserver>(
					[weak, sdp](std::string setErr) {
						const auto s = weak.lock();
						if (!s || s->stopped) {
							return;
						}
						if (!setErr.empty()) {
							s->emitFailed("SetLocalDescription failed: " + setErr);
							return;
						}
						s->beginGatherGate(sdp);
					});
				self->pc->SetLocalDescription(std::move(desc), setObs);
			});
		webrtc::PeerConnectionInterface::RTCOfferAnswerOptions opts;
		opts.offer_to_receive_audio = 1;
		opts.offer_to_receive_video = 1;
		impl->pc->CreateOffer(observer.get(), opts);
	});
}

void DeltaCallEngine::startIncoming(const std::string &remoteOfferSdp) {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl, remoteOfferSdp] {
		if (impl->stopped) {
			return;
		}
		impl->ensurePeerConnection();
		if (!impl->pc || impl->stopped) {
			return;
		}
		webrtc::SdpParseError parseErr;
		auto remoteDesc = webrtc::CreateSessionDescription(
			webrtc::SdpType::kOffer,
			remoteOfferSdp,
			&parseErr);
		if (!remoteDesc) {
			impl->emitFailed("Invalid remote SDP offer: " + parseErr.description);
			return;
		}
		auto weak = impl->weak_from_this();
		auto setRemoteObs = rtc::make_ref_counted<SetSdpObserver>(
			[weak](std::string err) {
				const auto self = weak.lock();
				if (!self || self->stopped || !self->pc) {
					return;
				}
				if (!err.empty()) {
					self->emitFailed("SetRemoteDescription(offer) failed: " + err);
					return;
				}
				self->attachIncomingTracks();
				auto createAnsObs = rtc::make_ref_counted<CreateSdpObserver>(
					[weak](std::unique_ptr<webrtc::SessionDescriptionInterface> desc, std::string ansErr) {
						const auto s = weak.lock();
						if (!s || s->stopped || !s->pc) {
							return;
						}
						if (!desc) {
							s->emitFailed("CreateAnswer failed: " + ansErr);
							return;
						}
						std::string sdp;
						desc->ToString(&sdp);
						auto setLocalObs = rtc::make_ref_counted<SetSdpObserver>(
							[weak, sdp](std::string localErr) {
								const auto s2 = weak.lock();
								if (!s2 || s2->stopped) {
									return;
								}
								if (!localErr.empty()) {
									s2->emitFailed("SetLocalDescription(answer) failed: " + localErr);
									return;
								}
								s2->beginGatherGate(sdp);
							});
						s->pc->SetLocalDescription(std::move(desc), setLocalObs);
					});
				webrtc::PeerConnectionInterface::RTCOfferAnswerOptions opts;
				self->pc->CreateAnswer(createAnsObs.get(), opts);
			});
		impl->pc->SetRemoteDescription(std::move(remoteDesc), setRemoteObs);
	});
}

void DeltaCallEngine::setRemoteAnswer(const std::string &remoteAnswerSdp) {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl, remoteAnswerSdp] {
		if (impl->stopped || !impl->pc) {
			return;
		}
		webrtc::SdpParseError parseErr;
		auto remoteDesc = webrtc::CreateSessionDescription(
			webrtc::SdpType::kAnswer,
			remoteAnswerSdp,
			&parseErr);
		if (!remoteDesc) {
			impl->emitFailed("Invalid remote SDP answer: " + parseErr.description);
			return;
		}
		auto weak = impl->weak_from_this();
		auto obs = rtc::make_ref_counted<SetSdpObserver>(
			[weak](std::string err) {
				if (const auto self = weak.lock(); self && !err.empty()) {
					self->emitFailed("SetRemoteDescription(answer) failed: " + err);
				}
			});
		impl->pc->SetRemoteDescription(std::move(remoteDesc), obs);
	});
}

void DeltaCallEngine::setAudioEnabled(bool enabled) {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl, enabled] {
		if (impl->stopped) {
			return;
		}
		impl->audioEnabled = enabled;
		if (impl->localAudioTrack) {
			impl->localAudioTrack->set_enabled(enabled);
		}
		impl->sendMutedState();
	});
}

void DeltaCallEngine::setVideoEnabled(bool enabled) {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl, enabled] {
		if (impl->stopped) {
			return;
		}
		impl->videoEnabled = enabled;
		if (impl->camera) {
			impl->camera->setEnabled(enabled);
		}
		if (impl->localVideoTrack) {
			impl->localVideoTrack->set_enabled(enabled);
		}
		impl->sendMutedState();
	});
}

void DeltaCallEngine::switchCamera(const std::string &deviceId) {
	auto impl = _impl;
	impl->threads->getMediaThread()->PostTask([impl, deviceId] {
		if (impl->stopped) {
			return;
		}
		impl->config.cameraDeviceId = deviceId;
		if (impl->camera) {
			impl->camera->setDevice(deviceId);
		}
	});
}

void DeltaCallEngine::stop() {
	if (!_impl) {
		return;
	}
	auto impl = _impl;
	impl->threads->getMediaThread()->BlockingCall([impl] {
		impl->shutdownOnMediaThread();
	});
}

} // namespace tgcalls
