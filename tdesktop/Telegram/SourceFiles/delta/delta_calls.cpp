/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_calls.h"

#include "delta/account_backend.h"
#include "delta/delta_bridge.h"
#include "delta/delta_rpc.h"
#include "delta/delta_theme.h"

#include "calls/calls_call.h"
#include "calls/calls_instance.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_user.h"
#include "history/history.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "storage/localstorage.h"
#include "webrtc/webrtc_create_adm.h"
#include "webrtc/webrtc_device_common.h"
#include "webrtc/webrtc_video_track.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "tgcalls/DeltaCallEngine.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

#include <memory>
#include <vector>

namespace Delta {
namespace {

[[nodiscard]] int EventInt(
		const QJsonObject &obj,
		const QString &camel,
		const QString &snake) {
	const auto v = obj.contains(camel) ? obj.value(camel) : obj.value(snake);
	return v.toInt();
}

[[nodiscard]] QString EventString(
		const QJsonObject &obj,
		const QString &camel,
		const QString &snake) {
	const auto v = obj.contains(camel) ? obj.value(camel) : obj.value(snake);
	return v.toString();
}

[[nodiscard]] bool EventBool(
		const QJsonObject &obj,
		const QString &camel,
		const QString &snake) {
	const auto v = obj.contains(camel) ? obj.value(camel) : obj.value(snake);
	return v.toBool();
}

[[nodiscard]] std::vector<tgcalls::DeltaIceServer> ParseIceServers(
		const QString &rawJson) {
	std::vector<tgcalls::DeltaIceServer> out;
	const auto doc = QJsonDocument::fromJson(rawJson.toUtf8());
	if (!doc.isArray()) {
		return out;
	}
	for (const auto &entry : doc.array()) {
		const auto obj = entry.toObject();
		tgcalls::DeltaIceServer server;
		const auto urlsVal = obj.value(u"urls"_q);
		if (urlsVal.isArray()) {
			for (const auto &u : urlsVal.toArray()) {
				const auto s = u.toString().toStdString();
				if (!s.empty()) {
					server.urls.push_back(s);
				}
			}
		} else if (urlsVal.isString()) {
			const auto s = urlsVal.toString().toStdString();
			if (!s.empty()) {
				server.urls.push_back(s);
			}
		}
		server.username = obj.value(u"username"_q).toString().toStdString();
		server.credential = obj.value(u"credential"_q).toString().toStdString();
		if (!server.urls.empty()) {
			out.push_back(std::move(server));
		}
	}
	return out;
}

struct CallPrivacyStore {
	bool loaded = false;
	QHash<int, CoreCallPrivacy> byAccount;
	rpl::event_stream<> changes;
};

[[nodiscard]] CallPrivacyStore &PrivacyStore() {
	static CallPrivacyStore instance;
	return instance;
}

[[nodiscard]] QString CallPrivacyPath() {
	const auto dir = cWorkingDir().isEmpty()
		? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
		: (cWorkingDir() + u"tdata"_q);
	return dir + u"/delta_call_privacy.json"_q;
}

[[nodiscard]] QString OptionToString(CallPrivacyOption opt) {
	switch (opt) {
	case CallPrivacyOption::Everybody: return u"everybody"_q;
	case CallPrivacyOption::MyContacts: return u"contacts"_q;
	case CallPrivacyOption::Nobody: return u"nobody"_q;
	}
	return u"everybody"_q;
}

[[nodiscard]] CallPrivacyOption OptionFromString(const QString &s) {
	if (s == u"contacts"_q) return CallPrivacyOption::MyContacts;
	if (s == u"nobody"_q) return CallPrivacyOption::Nobody;
	return CallPrivacyOption::Everybody;
}

[[nodiscard]] QStringList NormalizeAddressList(const QStringList &list) {
	QStringList out;
	for (const auto &raw : list) {
		const auto norm = raw.trimmed().toLower();
		if (!norm.isEmpty() && !out.contains(norm)) {
			out.push_back(norm);
		}
	}
	return out;
}

[[nodiscard]] QStringList ReadStringList(const QJsonValue &v) {
	QStringList out;
	for (const auto &item : v.toArray()) {
		const auto norm = item.toString().trimmed().toLower();
		if (!norm.isEmpty() && !out.contains(norm)) {
			out.push_back(norm);
		}
	}
	return out;
}

[[nodiscard]] QJsonArray WriteStringList(const QStringList &list) {
	QJsonArray arr;
	for (const auto &s : list) {
		arr.push_back(s);
	}
	return arr;
}

void EnsureCallPrivacyLoaded() {
	auto &store = PrivacyStore();
	if (store.loaded) {
		return;
	}
	store.loaded = true;
	QFile file(CallPrivacyPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto accounts = doc.object().value(u"accounts"_q).toObject();
	for (auto i = accounts.constBegin(); i != accounts.constEnd(); ++i) {
		bool ok = false;
		const auto id = i.key().toInt(&ok);
		if (!ok || id <= 0) {
			continue;
		}
		const auto o = i.value().toObject();
		CoreCallPrivacy p;
		p.whoCanCall = OptionFromString(o.value(u"whoCanCall"_q).toString());
		p.whoAlwaysAllow = ReadStringList(o.value(u"whoAlwaysAllow"_q));
		p.whoNeverAllow = ReadStringList(o.value(u"whoNeverAllow"_q));
		p.p2p = OptionFromString(o.value(u"p2p"_q).toString());
		p.p2pAlwaysAllow = ReadStringList(o.value(u"p2pAlwaysAllow"_q));
		p.p2pNeverAllow = ReadStringList(o.value(u"p2pNeverAllow"_q));
		store.byAccount.insert(id, std::move(p));
	}
}

void SaveCallPrivacyStore() {
	auto &store = PrivacyStore();
	const auto path = CallPrivacyPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject accounts;
	for (auto i = store.byAccount.constBegin(); i != store.byAccount.constEnd(); ++i) {
		const auto &p = i.value();
		QJsonObject o;
		o.insert(u"whoCanCall"_q, OptionToString(p.whoCanCall));
		o.insert(u"whoAlwaysAllow"_q, WriteStringList(p.whoAlwaysAllow));
		o.insert(u"whoNeverAllow"_q, WriteStringList(p.whoNeverAllow));
		o.insert(u"p2p"_q, OptionToString(p.p2p));
		o.insert(u"p2pAlwaysAllow"_q, WriteStringList(p.p2pAlwaysAllow));
		o.insert(u"p2pNeverAllow"_q, WriteStringList(p.p2pNeverAllow));
		accounts.insert(QString::number(i.key()), o);
	}
	QJsonObject root;
	root.insert(u"accounts"_q, accounts);
	QSaveFile out(path);
	if (out.open(QIODevice::WriteOnly)) {
		out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		out.commit();
	}
}

[[nodiscard]] bool EvaluatePrivacyRule(
		CallPrivacyOption option,
		const QStringList &alwaysAllow,
		const QStringList &neverAllow,
		const QString &peerAddress,
		bool isMyContact) {
	const auto addr = peerAddress.trimmed().toLower();
	if (!addr.isEmpty()) {
		if (alwaysAllow.contains(addr)) {
			return true;
		}
		if (neverAllow.contains(addr)) {
			return false;
		}
	}
	switch (option) {
	case CallPrivacyOption::Everybody: return true;
	case CallPrivacyOption::MyContacts: return isMyContact;
	case CallPrivacyOption::Nobody: return false;
	}
	return true;
}

[[nodiscard]] QString ExtractPeerAddress(const QJsonObject &chatObj) {
	for (const auto &c : chatObj.value(u"contacts"_q).toArray()) {
		const auto obj = c.toObject();
		if (obj.value(u"id"_q).toInt() != 1) {
			const auto addr = obj.value(u"address"_q).toString().trimmed().toLower();
			if (!addr.isEmpty()) {
				return addr;
			}
		}
	}
	return QString();
}

[[nodiscard]] Calls::CoreCallAccountInfo BuildAccountInfo(int accountId, int chatId) {
	Calls::CoreCallAccountInfo info;
	info.accountId = accountId;
	info.chatId = chatId;
	info.themeGradient = CallThemeGradientForAccount(accountId);
	for (const auto &entry : CachedProfiles()) {
		const auto obj = entry.toObject();
		if (obj.value(u"id"_q).toInt() != accountId) {
			continue;
		}
		auto name = obj.value(u"displayName"_q).toString().trimmed();
		if (name.isEmpty()) {
			name = obj.value(u"addr"_q).toString().trimmed();
		}
		info.name = name;
		info.avatarPath = obj.value(u"profileImage"_q).toString();
		const auto colorStr = obj.value(u"color"_q).toString();
		if (!colorStr.isEmpty()) {
			info.fallbackColor = QColor(colorStr);
		}
		break;
	}
	return info;
}

class CoreCallController final {
public:
	static CoreCallController &Instance() {
		static CoreCallController instance;
		return instance;
	}

	[[nodiscard]] bool hasActiveCall() const {
		return _active != nullptr;
	}

	void startOutgoing(
			not_null<UserData*> peer,
			bool withVideo) {
		if (_active) {
			Core::App().calls().activateCurrentCall();
			return;
		}
		const auto accountId = ActiveAccountId();
		const auto chatId = ChatIdForUser(peerToUser(peer->id).bare);
		const auto rpc = SharedRpc();
		if (accountId <= 0 || chatId <= 0 || !rpc) {
			return;
		}

		auto session = std::make_unique<ActiveSession>();
		session->accountId = accountId;
		session->chatId = chatId;
		session->outgoing = true;
		session->withVideo = withVideo;
		session->peer = peer;
		session->rpc = rpc;
		const auto guard = session->guard;

		auto callbacks = makeCallbacks(guard);
		const auto call = Core::App().calls().createCoreCall(
			peer,
			Calls::CallType::Outgoing,
			withVideo,
			std::move(callbacks));
		if (!call) {
			return;
		}
		session->call = base::make_weak(call);
		_active = std::move(session);
		populateAccountInfo(guard, call, accountId, chatId, rpc);
		call->lifetime().add([this, weakGuard = std::weak_ptr<bool>(guard)] {
			if (!weakGuard.expired() && _active) {
				finishSession(Calls::Call::State::Ended, true);
			}
		});

		const auto privacy = GetCoreCallPrivacy(accountId);
		const auto needsPeerCheck = (privacy.p2p == CallPrivacyOption::MyContacts)
			|| !privacy.p2pAlwaysAllow.isEmpty()
			|| !privacy.p2pNeverAllow.isEmpty();
		if (!needsPeerCheck) {
			_active->forceRelay = (privacy.p2p == CallPrivacyOption::Nobody);
			fetchIceAndStart(guard, true, QString());
		} else {
			CallOwnedDeltaRpc(
				rpc,
				u"get_full_chat_by_id"_q,
				QJsonArray{ accountId, chatId },
				[this, weakGuard = std::weak_ptr<bool>(guard), privacy](QJsonObject reply) {
					if (weakGuard.expired() || !_active) {
						return;
					}
					const auto res = reply.value(u"result"_q).toObject();
					const auto addr = ExtractPeerAddress(res);
					const auto isMyContact = !res.value(u"isContactRequest"_q).toBool();
					const auto allowP2p = EvaluatePrivacyRule(
						privacy.p2p,
						privacy.p2pAlwaysAllow,
						privacy.p2pNeverAllow,
						addr,
						isMyContact);
					_active->forceRelay = !allowP2p;
					fetchIceAndStart(weakGuard, true, QString());
				});
		}
	}

	void handleEvent(int accountId, const QJsonObject &event) {
		const auto kind = event.value(u"kind"_q).toString();
		if (kind == u"IncomingCall"_q) {
			handleIncomingCall(accountId, event);
		} else if (kind == u"OutgoingCallAccepted"_q) {
			handleOutgoingAccepted(accountId, event);
		} else if (kind == u"IncomingCallAccepted"_q) {
			handleIncomingAcceptedElsewhere(accountId, event);
		} else if (kind == u"CallEnded"_q) {
			handleCallEnded(accountId, event);
		}
	}

	void endActiveCall() {
		if (!_active) {
			return;
		}
		finishSession(Calls::Call::State::Ended, true);
	}

private:
	struct ActiveSession {
		int accountId = 0;
		int chatId = 0;
		int callMsgId = 0;
		bool outgoing = false;
		bool accepted = false;
		bool established = false;
		bool withVideo = false;
		bool forceRelay = false;
		QString pendingOfferSdp;
		UserData *peer = nullptr;
		std::shared_ptr<DeltaRpc> rpc;
		base::weak_ptr<Calls::Call> call;
		std::unique_ptr<tgcalls::DeltaCallEngine> engine;
		std::shared_ptr<bool> guard = std::make_shared<bool>(true);
	};

	Calls::CoreCallCallbacks makeCallbacks(std::weak_ptr<bool> weakGuard) {
		Calls::CoreCallCallbacks cb;
		cb.answer = [this, weakGuard](bool video) {
			if (weakGuard.expired() || !_active || _active->outgoing || _active->accepted) {
				return;
			}
			_active->accepted = true;
			_active->withVideo = video;
			if (const auto call = _active->call.get()) {
				call->applyCoreState(Calls::Call::State::ExchangingKeys);
			}
			fetchIceAndStart(weakGuard, false, _active->pendingOfferSdp);
		};
		cb.hangup = [this, weakGuard] {
			if (weakGuard.expired() || !_active) {
				return;
			}
			finishSession(Calls::Call::State::Ended, true);
		};
		cb.setMuted = [this, weakGuard](bool muted) {
			if (weakGuard.expired() || !_active) {
				return;
			}
			if (_active->engine) {
				_active->engine->setAudioEnabled(!muted);
			}
		};
		cb.setVideoEnabled = [this, weakGuard](bool enabled) {
			if (weakGuard.expired() || !_active) {
				return;
			}
			_active->withVideo = enabled;
			if (_active->engine) {
				_active->engine->setVideoEnabled(enabled);
			}
		};
		cb.switchCamera = [this, weakGuard](QString deviceId) {
			if (weakGuard.expired() || !_active) {
				return;
			}
			if (_active->engine) {
				_active->engine->switchCamera(deviceId.toStdString());
			}
		};
		cb.redial = [this, weakGuard] {
			if (weakGuard.expired() || !_active) {
				return;
			}
			const auto peer = _active->peer;
			const auto withVideo = _active->withVideo;
			finishSession(Calls::Call::State::Ended, false);
			if (peer) {
				startOutgoing(peer, withVideo);
			}
		};
		cb.openChat = [this, weakGuard] {
			if (weakGuard.expired() || !_active) {
				return;
			}
			const auto accountId = _active->accountId;
			const auto chatId = _active->chatId;
			const auto callWeak = _active->call;
			const auto openPeerInMainWindow = [callWeak](UserData *targetPeer, bool allowShowPanelIfAlreadyOpen) {
				if (!targetPeer) {
					return;
				}
				if (const auto window = Core::App().activePrimaryWindow()) {
					window->activate();
					if (const auto controller = window->sessionController()) {
						const auto currentPeer = controller->activeChatCurrent().peer();
						if (allowShowPanelIfAlreadyOpen && currentPeer == targetPeer) {
							if (const auto c = callWeak.get()) {
								Core::App().calls().showInfoPanel(c);
							}
							return;
						}
						controller->showPeerHistory(
							targetPeer,
							Window::SectionShow::Way::ClearStack);
					}
				}
			};
			auto &domain = Core::App().domain();
			const auto wasOnCore = UsesCoreBackend(&domain.active());
			if (!wasOnCore) {
				for (const auto &[idx, account] : domain.accounts()) {
					if (UsesCoreBackend(account.get())) {
						domain.activate(account.get());
						break;
					}
				}
			}
			if (accountId > 0 && accountId != ActiveAccountId()) {
				SwitchProfile(accountId, [chatId, openPeerInMainWindow](QString error) {
					if (!error.isEmpty()) {
						return;
					}
					crl::on_main([chatId, openPeerInMainWindow] {
						openPeerInMainWindow(UserForChatId(chatId), false);
					});
				});
			} else {
				openPeerInMainWindow(UserForChatId(chatId), wasOnCore);
			}
		};
		return cb;
	}

	void populateAccountInfo(
			std::weak_ptr<bool> weakGuard,
			not_null<Calls::Call*> call,
			int accountId,
			int chatId,
			const std::shared_ptr<DeltaRpc> &rpc) {
		auto info = BuildAccountInfo(accountId, chatId);
		const auto needsFetch = info.name.isEmpty() && info.avatarPath.isEmpty();
		call->applyCoreAccountInfo(info);
		if (!needsFetch || !rpc || accountId <= 0) {
			return;
		}
		const auto weakCall = base::make_weak(call);
		CallOwnedDeltaRpc(
			rpc,
			u"get_account_info"_q,
			QJsonArray{ accountId },
			[weakGuard, weakCall, accountId, chatId](QJsonObject reply) {
				if (weakGuard.expired()) {
					return;
				}
				const auto c = weakCall.get();
				if (!c) {
					return;
				}
				const auto res = reply.value(u"result"_q).toObject();
				Calls::CoreCallAccountInfo fetched;
				fetched.accountId = accountId;
				fetched.chatId = chatId;
				fetched.themeGradient = CallThemeGradientForAccount(accountId);
				fetched.name = res.value(u"displayName"_q).toString().trimmed();
				if (fetched.name.isEmpty()) {
					fetched.name = res.value(u"addr"_q).toString().trimmed();
				}
				fetched.avatarPath = res.value(u"profileImage"_q).toString();
				const auto colorStr = res.value(u"color"_q).toString();
				if (!colorStr.isEmpty()) {
					fetched.fallbackColor = QColor(colorStr);
				}
				c->applyCoreAccountInfo(std::move(fetched));
			});
	}

	void handleIncomingCall(int accountId, const QJsonObject &event) {
		const auto chatId = EventInt(event, u"chatId"_q, u"chat_id"_q);
		const auto msgId = EventInt(event, u"msgId"_q, u"msg_id"_q);
		const auto offer = EventString(event, u"placeCallInfo"_q, u"place_call_info"_q);
		const auto hasVideo = EventBool(event, u"hasVideo"_q, u"has_video"_q);
		const auto rpc = SharedRpc();
		if (chatId <= 0 || msgId <= 0 || offer.isEmpty() || !rpc) {
			return;
		}
		if (_active) {
			// Busy with another call; decline the incoming one.
			CallOwnedDeltaRpc(rpc, u"end_call"_q, QJsonArray{ accountId, msgId }, nullptr);
			return;
		}

		const auto privacy = GetCoreCallPrivacy(accountId);
		const auto presentIncoming = [this, accountId, chatId, msgId, offer, hasVideo, rpc](
				const QString &name,
				const QString &avatarPath,
				bool forceRelay) {
			if (_active) {
				CallOwnedDeltaRpc(rpc, u"end_call"_q, QJsonArray{ accountId, msgId }, nullptr);
				return;
			}
			const auto peer = UserForCallChat(accountId, chatId, name, avatarPath);
			if (!peer) {
				return;
			}
			auto session = std::make_unique<ActiveSession>();
			session->accountId = accountId;
			session->chatId = chatId;
			session->callMsgId = msgId;
			session->outgoing = false;
			session->withVideo = hasVideo;
			session->forceRelay = forceRelay;
			session->pendingOfferSdp = offer;
			session->peer = peer;
			session->rpc = rpc;
			const auto guard = session->guard;

			auto callbacks = makeCallbacks(guard);
			const auto call = Core::App().calls().createCoreCall(
				peer,
				Calls::CallType::Incoming,
				hasVideo,
				std::move(callbacks));
			if (!call) {
				return;
			}
			session->call = base::make_weak(call);
			_active = std::move(session);
			populateAccountInfo(guard, call, accountId, chatId, rpc);
			call->lifetime().add([this, weakGuard = std::weak_ptr<bool>(guard)] {
				if (!weakGuard.expired() && _active) {
					finishSession(Calls::Call::State::Ended, true);
				}
			});
		};

		const auto needsChatLookup = (accountId > 0 && accountId != ActiveAccountId())
			|| (privacy.whoCanCall != CallPrivacyOption::Everybody)
			|| !privacy.whoNeverAllow.isEmpty()
			|| (privacy.p2p == CallPrivacyOption::MyContacts)
			|| !privacy.p2pAlwaysAllow.isEmpty()
			|| !privacy.p2pNeverAllow.isEmpty();

		if (needsChatLookup) {
			CallOwnedDeltaRpc(
				rpc,
				u"get_full_chat_by_id"_q,
				QJsonArray{ accountId, chatId },
				[presentIncoming, rpc, accountId, msgId, privacy](QJsonObject reply) {
					const auto res = reply.value(u"result"_q).toObject();
					const auto addr = ExtractPeerAddress(res);
					const auto isMyContact = !res.value(u"isContactRequest"_q).toBool();
					const auto allowCall = EvaluatePrivacyRule(
						privacy.whoCanCall,
						privacy.whoAlwaysAllow,
						privacy.whoNeverAllow,
						addr,
						isMyContact);
					if (!allowCall) {
						CallOwnedDeltaRpc(
							rpc,
							u"end_call"_q,
							QJsonArray{ accountId, msgId },
							nullptr);
						return;
					}
					const auto allowP2p = EvaluatePrivacyRule(
						privacy.p2p,
						privacy.p2pAlwaysAllow,
						privacy.p2pNeverAllow,
						addr,
						isMyContact);
					presentIncoming(
						res.value(u"name"_q).toString(),
						res.value(u"profileImage"_q).toString(),
						!allowP2p);
				});
			return;
		}
		presentIncoming(
			QString(),
			QString(),
			privacy.p2p == CallPrivacyOption::Nobody);
	}

	void handleOutgoingAccepted(int accountId, const QJsonObject &event) {
		if (!_active || !_active->outgoing || _active->accountId != accountId) {
			return;
		}
		const auto msgId = EventInt(event, u"msgId"_q, u"msg_id"_q);
		const auto answer = EventString(event, u"acceptCallInfo"_q, u"accept_call_info"_q);
		if (_active->callMsgId != 0 && msgId != 0 && msgId != _active->callMsgId) {
			return;
		}
		if (answer.isEmpty()) {
			return;
		}
		_active->accepted = true;
		if (const auto call = _active->call.get()) {
			call->applyCoreState(Calls::Call::State::ExchangingKeys);
		}
		if (_active->engine) {
			_active->engine->setRemoteAnswer(answer.toStdString());
		}
	}

	void handleIncomingAcceptedElsewhere(int accountId, const QJsonObject &event) {
		if (!_active || _active->outgoing || _active->accountId != accountId) {
			return;
		}
		const auto msgId = EventInt(event, u"msgId"_q, u"msg_id"_q);
		if (msgId != 0 && msgId != _active->callMsgId) {
			return;
		}
		if (!_active->accepted) {
			finishSession(Calls::Call::State::EndedByOtherDevice, false);
		}
	}

	void handleCallEnded(int accountId, const QJsonObject &event) {
		if (!_active || _active->accountId != accountId) {
			return;
		}
		const auto msgId = EventInt(event, u"msgId"_q, u"msg_id"_q);
		if (_active->callMsgId != 0 && msgId != 0 && msgId != _active->callMsgId) {
			return;
		}
		const auto showBusy = _active->outgoing && !_active->established && !_active->accepted;
		if (showBusy) {
			if (_active->engine) {
				_active->engine->stop();
				_active->engine.reset();
			}
			_active->callMsgId = 0;
			if (const auto call = _active->call.get()) {
				call->applyCoreState(Calls::Call::State::Busy);
			}
			return;
		}
		finishSession(Calls::Call::State::Ended, false);
	}

	void fetchIceAndStart(
			std::weak_ptr<bool> weakGuard,
			bool outgoing,
			const QString &remoteOffer) {
		if (weakGuard.expired() || !_active || !_active->rpc) {
			return;
		}
		CallOwnedDeltaRpc(
			_active->rpc,
			u"ice_servers"_q,
			QJsonArray{ _active->accountId },
			[this, weakGuard, outgoing, remoteOffer](QJsonObject reply) {
				if (weakGuard.expired() || !_active) {
					return;
				}
				const auto raw = reply.value(u"result"_q).toString();
				const auto servers = ParseIceServers(raw);
				startEngine(weakGuard, servers, outgoing, remoteOffer);
			});
	}

	void startEngine(
			std::weak_ptr<bool> weakGuard,
			const std::vector<tgcalls::DeltaIceServer> &servers,
			bool outgoing,
			const QString &remoteOffer) {
		if (weakGuard.expired() || !_active) {
			return;
		}
		// The user may have turned video on or off since the call was started.
		const auto withVideo = _active->withVideo;
		const auto call = _active->call.get();
		if (!call) {
			finishSession(Calls::Call::State::Ended, true);
			return;
		}
		const auto weakCall = _active->call;

		tgcalls::DeltaCallEngineConfig cfg;
		cfg.iceServers = servers;
		cfg.startWithVideo = withVideo;
		cfg.forceRelay = _active->forceRelay;
		cfg.cameraDeviceId = Core::App().settings().cameraDeviceId().toStdString();
		cfg.localVideoSink = call->videoOutgoing()->sink();
		cfg.remoteVideoSink = call->videoIncoming()->sink();
		cfg.createAudioDeviceModule = Webrtc::AudioDeviceModuleCreator(
			[weakCall](Fn<void(Webrtc::DeviceResolvedId)> cb) {
				crl::on_main(weakCall, [weakCall, cb = std::move(cb)]() mutable {
					if (const auto c = weakCall.get()) {
						c->setCoreAudioDeviceCallback(std::move(cb));
					}
				});
			});

		cfg.onLocalSdpReady = [this, weakGuard, outgoing, withVideo](std::string sdp) {
			crl::on_main([this, weakGuard, outgoing, withVideo, sdp = QString::fromStdString(sdp)] {
				if (weakGuard.expired() || !_active || !_active->rpc) {
					return;
				}
				if (outgoing) {
					CallOwnedDeltaRpc(
						_active->rpc,
						u"place_outgoing_call"_q,
						QJsonArray{ _active->accountId, _active->chatId, sdp, withVideo },
						[this, weakGuard](QJsonObject reply) {
							if (weakGuard.expired() || !_active) {
								return;
							}
							if (reply.contains(u"error"_q)) {
								finishSession(Calls::Call::State::Failed, false);
								return;
							}
							_active->callMsgId = reply.value(u"result"_q).toInt();
							if (const auto c = _active->call.get()) {
								c->applyCoreState(Calls::Call::State::Ringing);
							}
						});
				} else {
					CallOwnedDeltaRpc(
						_active->rpc,
						u"accept_incoming_call"_q,
						QJsonArray{ _active->accountId, _active->callMsgId, sdp },
						[this, weakGuard](QJsonObject reply) {
							if (weakGuard.expired() || !_active) {
								return;
							}
							if (reply.contains(u"error"_q)) {
								finishSession(Calls::Call::State::Failed, false);
							}
						});
				}
			});
		};

		cfg.onConnected = [this, weakGuard] {
			crl::on_main([this, weakGuard] {
				if (weakGuard.expired() || !_active) {
					return;
				}
				_active->established = true;
				if (const auto c = _active->call.get()) {
					c->applyCoreState(Calls::Call::State::Established);
				}
			});
		};

		cfg.onFailed = [this, weakGuard](std::string) {
			crl::on_main([this, weakGuard] {
				if (weakGuard.expired() || !_active) {
					return;
				}
				finishSession(Calls::Call::State::Failed, true);
			});
		};

		cfg.onRemoteMutedState = [this, weakGuard](bool audioEnabled, bool videoEnabled) {
			crl::on_main([this, weakGuard, audioEnabled, videoEnabled] {
				if (weakGuard.expired() || !_active) {
					return;
				}
				if (const auto c = _active->call.get()) {
					c->applyCoreRemoteMediaState(audioEnabled, videoEnabled);
				}
			});
		};

		cfg.onRelayStateChanged = [this, weakGuard](bool isRelayUsed) {
			crl::on_main([this, weakGuard, isRelayUsed] {
				if (weakGuard.expired() || !_active) {
					return;
				}
				if (const auto c = _active->call.get()) {
					c->applyCoreRelayUsed(isRelayUsed);
				}
			});
		};

		_active->engine = std::make_unique<tgcalls::DeltaCallEngine>(std::move(cfg));
		if (call->muted()) {
			_active->engine->setAudioEnabled(false);
		}
		if (outgoing) {
			_active->engine->startOutgoing();
		} else {
			_active->engine->startIncoming(remoteOffer.toStdString());
		}
	}

	void finishSession(Calls::Call::State finalState, bool notifyCore) {
		if (!_active) {
			return;
		}
		auto session = std::move(_active);
		if (session->engine) {
			session->engine->stop();
			session->engine.reset();
		}
		if (notifyCore && session->rpc && session->callMsgId > 0) {
			CallOwnedDeltaRpc(
				session->rpc,
				u"end_call"_q,
				QJsonArray{ session->accountId, session->callMsgId },
				nullptr);
		}
		if (const auto call = session->call.get()) {
			call->applyCoreState(finalState);
		}
	}

	std::unique_ptr<ActiveSession> _active;
};

} // namespace

void StartCoreCall(
		not_null<UserData*> peer,
		bool withVideo) {
	CoreCallController::Instance().startOutgoing(peer, withVideo);
}

void StartCoreCall(
		not_null<Window::SessionController*> controller,
		not_null<UserData*> peer,
		bool withVideo) {
	Q_UNUSED(controller);
	StartCoreCall(peer, withVideo);
}

void HandleCoreCallEvent(int accountId, const QJsonObject &event) {
	CoreCallController::Instance().handleEvent(accountId, event);
}

void EndActiveCoreCall() {
	CoreCallController::Instance().endActiveCall();
}

bool HasActiveCoreCall() {
	return CoreCallController::Instance().hasActiveCall();
}

CoreCallPrivacy GetCoreCallPrivacy(int accountId) {
	EnsureCallPrivacyLoaded();
	const auto &store = PrivacyStore();
	if (accountId > 0 && store.byAccount.contains(accountId)) {
		return store.byAccount.value(accountId);
	}
	return CoreCallPrivacy{};
}

void SetCoreCallPrivacy(int accountId, CoreCallPrivacy privacy) {
	if (accountId <= 0) {
		return;
	}
	EnsureCallPrivacyLoaded();
	privacy.whoAlwaysAllow = NormalizeAddressList(privacy.whoAlwaysAllow);
	privacy.whoNeverAllow = NormalizeAddressList(privacy.whoNeverAllow);
	privacy.p2pAlwaysAllow = NormalizeAddressList(privacy.p2pAlwaysAllow);
	privacy.p2pNeverAllow = NormalizeAddressList(privacy.p2pNeverAllow);
	auto &store = PrivacyStore();
	store.byAccount.insert(accountId, std::move(privacy));
	SaveCallPrivacyStore();
	store.changes.fire({});
}

rpl::producer<> CoreCallPrivacyChanges() {
	return PrivacyStore().changes.events();
}

QString CoreCallPrivacySummary(int accountId) {
	const auto p = GetCoreCallPrivacy(accountId);
	auto base = [&] {
		switch (p.whoCanCall) {
		case CallPrivacyOption::Everybody: return u"Everybody"_q;
		case CallPrivacyOption::MyContacts: return u"My Contacts"_q;
		case CallPrivacyOption::Nobody: return u"Nobody"_q;
		}
		return u"Everybody"_q;
	}();
	const auto plus = p.whoAlwaysAllow.size();
	const auto minus = p.whoNeverAllow.size();
	if (plus > 0 && minus > 0) {
		base += u" (+%1, -%2)"_q.arg(plus).arg(minus);
	} else if (plus > 0) {
		base += u" (+%1)"_q.arg(plus);
	} else if (minus > 0) {
		base += u" (-%1)"_q.arg(minus);
	}
	return base;
}

} // namespace Delta
