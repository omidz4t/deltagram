/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_webxdc.h"

#include "delta/core_accounts_path.h"
#include "delta/delta_bridge.h"
#include "delta/delta_rpc.h"
#include "delta/webxdc_storage.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/file_utilities.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "webview/webview_data_stream_memory.h"
#include "webview/webview_dialog.h"
#include "webview/webview_embed.h"
#include "webview/webview_interface.h"
#include "window/window_session_controller.h"
#include "styles/style_window.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>

#include <algorithm>
#include <map>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace Delta {
namespace {

struct InstanceKey {
	int accountId = 0;
	int msgId = 0;

	friend bool operator==(const InstanceKey &, const InstanceKey &) = default;
	friend bool operator<(const InstanceKey &a, const InstanceKey &b) {
		return std::tie(a.accountId, a.msgId) < std::tie(b.accountId, b.msgId);
	}
};

[[nodiscard]] bool HasError(const QJsonObject &reply) {
	return reply.contains(u"error"_q);
}

[[nodiscard]] QString ErrorText(const QJsonObject &reply) {
	const auto error = reply.value(u"error"_q);
	if (error.isObject()) {
		const auto message = error.toObject().value(u"message"_q).toString();
		if (!message.isEmpty()) {
			return message;
		}
	}
	if (error.isString()) {
		return error.toString();
	}
	return u"Webxdc request failed."_q;
}

[[nodiscard]] QString WebxdcStorageRoot(
		const std::shared_ptr<DeltaRpc> &rpc) {
	// The saved path may already name a folder used only after a restart.
	auto base = rpc ? rpc->accountsPath() : QString();
	if (base.isEmpty()) {
		base = ResolveCoreAccountsPath();
	}
	if (base.isEmpty()) {
		base = QStandardPaths::writableLocation(
			QStandardPaths::AppLocalDataLocation);
	}
	return base + u"/.webxdc-storage"_q;
}

[[nodiscard]] QString CleanArchivePath(const std::string &rawId) {
	auto path = QString::fromStdString(rawId);
	if (const auto hash = path.indexOf('#'); hash >= 0) {
		path = path.left(hash);
	}
	if (const auto query = path.indexOf('?'); query >= 0) {
		path = path.left(query);
	}
	path = QUrl::fromPercentEncoding(path.toUtf8());
	while (path.startsWith('/')) {
		path.remove(0, 1);
	}
	if (path.isEmpty()) {
		return u"index.html"_q;
	}
	const auto parts = path.split('/', Qt::SkipEmptyParts);
	for (const auto &part : parts) {
		if (part == u"."_q || part == u".."_q) {
			return QString();
		}
	}
	return parts.join('/');
}

[[nodiscard]] std::string MimeForPath(const QString &path) {
	const auto ext = QFileInfo(path).suffix().toLower();
	if (ext == u"html"_q || ext == u"htm"_q) return "text/html; charset=utf-8";
	if (ext == u"js"_q || ext == u"mjs"_q) return "application/javascript; charset=utf-8";
	if (ext == u"css"_q) return "text/css; charset=utf-8";
	if (ext == u"json"_q) return "application/json; charset=utf-8";
	if (ext == u"svg"_q) return "image/svg+xml";
	if (ext == u"png"_q) return "image/png";
	if (ext == u"jpg"_q || ext == u"jpeg"_q) return "image/jpeg";
	if (ext == u"webp"_q) return "image/webp";
	if (ext == u"gif"_q) return "image/gif";
	if (ext == u"ico"_q) return "image/x-icon";
	if (ext == u"wasm"_q) return "application/wasm";
	if (ext == u"woff"_q) return "font/woff";
	if (ext == u"woff2"_q) return "font/woff2";
	if (ext == u"ttf"_q) return "font/ttf";
	if (ext == u"otf"_q) return "font/otf";
	if (ext == u"mp3"_q) return "audio/mpeg";
	if (ext == u"ogg"_q || ext == u"oga"_q) return "audio/ogg";
	if (ext == u"wav"_q) return "audio/wav";
	if (ext == u"mp4"_q) return "video/mp4";
	if (ext == u"webm"_q) return "video/webm";
	if (ext == u"xml"_q) return "application/xml; charset=utf-8";
	if (ext == u"txt"_q || ext == u"md"_q) return "text/plain; charset=utf-8";
	// Never return application/pdf (prevents PDF viewer sandbox bypass).
	return "application/octet-stream";
}

[[nodiscard]] QByteArray BuildWebRtcBlockerJs() {
	return QByteArray(R"JS(
(() => {
  const blocked = function() {
    throw new Error("WebRTC is disabled in Webxdc.");
  };
  for (const name of [
    "RTCPeerConnection",
    "webkitRTCPeerConnection",
    "mozRTCPeerConnection",
    "RTCSessionDescription",
    "RTCIceCandidate"
  ]) {
    try {
      Object.defineProperty(window, name, {
        value: blocked,
        writable: false,
        configurable: false
      });
    } catch (_) {}
  }
})();
)JS");
}

[[nodiscard]] QByteArray BuildWebxdcJs(
		const QString &selfAddr,
		const QString &selfName,
		int sendUpdateInterval,
		int sendUpdateMaxSize,
		bool isAppSender,
		bool isBroadcast,
		const QString &windowTitle) {
	const auto addrB64 = QString::fromLatin1(selfAddr.toUtf8().toBase64());
	const auto nameB64 = QString::fromLatin1(selfName.toUtf8().toBase64());
	const auto titleB64 = QString::fromLatin1(windowTitle.toUtf8().toBase64());
	auto js = QString::fromUtf8(R"JS(
(() => {
  if (window.webxdc) {
    return;
  }
  const decodeUtf8 = (b64) => {
    const bin = atob(b64);
    const bytes = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) {
      bytes[i] = bin.charCodeAt(i);
    }
    return new TextDecoder("utf-8").decode(bytes);
  };

  const selfAddr = decodeUtf8("__SELF_ADDR_B64__");
  const selfName = decodeUtf8("__SELF_NAME_B64__");
  const appTitle = decodeUtf8("__TITLE_B64__");

  if (appTitle && !document.title) {
    try { document.title = appTitle; } catch (_) {}
  }

  let nextCallId = 1;
  const pendingCalls = new Map();

  const callHost = (type, payload) => new Promise((resolve, reject) => {
    const id = nextCallId++;
    pendingCalls.set(id, { resolve, reject });
    try {
      window.external.invoke(JSON.stringify({ type, id, ...(payload || {}) }));
    } catch (err) {
      pendingCalls.delete(id);
      reject(err);
    }
  });

  window.__webxdcResolve = (id, ok, result) => {
    const entry = pendingCalls.get(id);
    if (!entry) return;
    pendingCalls.delete(id);
    if (ok) entry.resolve(result);
    else entry.reject(new Error(typeof result === "string" ? result : "Webxdc call failed"));
  };

  let updateListener = null;
  let lastSerial = 0;
  let isRunning = false;
  let isScheduled = false;
  let realtimeListener = null;
  let realtimeChannel = null;

  const fetchAndDispatchUpdates = async () => {
    if (!updateListener) return;
    if (isRunning) {
      isScheduled = true;
      return;
    }
    isRunning = true;
    try {
      do {
        isScheduled = false;
        const raw = await callHost("getStatusUpdates", { serial: lastSerial });
        const list = typeof raw === "string" ? JSON.parse(raw || "[]") : (Array.isArray(raw) ? raw : []);
        for (const item of list) {
          if (item && typeof item.serial === "number" && item.serial > lastSerial) {
            lastSerial = item.serial;
          }
          if (updateListener) {
            try {
              updateListener(item);
            } catch (err) {
              console.error("[webxdc] update listener error:", err);
            }
          }
        }
      } while (isScheduled && updateListener);
    } finally {
      isRunning = false;
    }
  };

  window.__webxdcUpdate = () => {
    fetchAndDispatchUpdates().catch((err) => {
      console.error("[webxdc] update fetch failed:", err);
    });
  };

  window.__webxdcRealtimeData = (arr) => {
    if (!realtimeListener || !Array.isArray(arr)) return;
    try {
      realtimeListener(new Uint8Array(arr));
    } catch (err) {
      console.error("[webxdc] realtime listener error:", err);
    }
  };

  const toBase64 = (bytes) => {
    let bin = "";
    const chunk = 0x8000;
    for (let i = 0; i < bytes.length; i += chunk) {
      bin += String.fromCharCode.apply(null, bytes.subarray(i, i + chunk));
    }
    return btoa(bin);
  };

  const readFilePayload = async (file) => {
    if (!file || !file.name) {
      throw new Error("sendToChat file must have a name");
    }
    if (typeof file.base64 === "string") {
      return { name: String(file.name), base64: file.base64 };
    }
    if (typeof file.plainText === "string") {
      const bytes = new TextEncoder().encode(file.plainText);
      return { name: String(file.name), base64: toBase64(bytes) };
    }
    if (file.blob instanceof Blob) {
      const buf = await file.blob.arrayBuffer();
      return { name: String(file.name), base64: toBase64(new Uint8Array(buf)) };
    }
    throw new Error("sendToChat file requires base64, plainText, or blob");
  };

  const api = {
    selfAddr,
    selfName,
    sendUpdateInterval: __SEND_INTERVAL__,
    sendUpdateMaxSize: __SEND_MAX_SIZE__,
    isAppSender: __IS_APP_SENDER__,
    isBroadcast: __IS_BROADCAST__,

    setUpdateListener(cb, serial = 0) {
      updateListener = typeof cb === "function" ? cb : null;
      lastSerial = typeof serial === "number" ? serial : 0;
      return fetchAndDispatchUpdates();
    },

    async getAllUpdates() {
      const raw = await callHost("getStatusUpdates", { serial: 0 });
      return typeof raw === "string" ? JSON.parse(raw || "[]") : (Array.isArray(raw) ? raw : []);
    },

    sendUpdate(update, descr) {
      const json = JSON.stringify(update || {});
      const description = typeof descr === "string" ? descr : "";
      callHost("sendStatusUpdate", { update: json, descr: description }).catch((err) => {
        console.error("[webxdc] sendUpdate failed:", err);
      });
    },

    async sendToChat(message) {
      if (!message || (typeof message.text !== "string" && !message.file)) {
        throw new Error("sendToChat requires text or file");
      }
      const payload = {
        text: typeof message.text === "string" ? message.text : "",
      };
      if (message.file) {
        payload.file = await readFilePayload(message.file);
      }
      await callHost("sendToChat", payload);
    },

    async importFiles(filter) {
      const result = await callHost("importFiles", {
        extensions: Array.isArray(filter && filter.extensions) ? filter.extensions : [],
        multiple: Boolean(filter && filter.multiple),
      });
      const files = [];
      for (const item of (Array.isArray(result) ? result : [])) {
        const bin = atob(item.base64 || "");
        const bytes = new Uint8Array(bin.length);
        for (let i = 0; i < bin.length; i++) {
          bytes[i] = bin.charCodeAt(i);
        }
        files.push(new File([bytes], item.name || "file", {
          type: item.mime || "application/octet-stream",
        }));
      }
      return files;
    },

    joinRealtimeChannel() {
      if (realtimeChannel) {
        return realtimeChannel;
      }
      let active = true;
      callHost("joinRealtime", {}).catch((err) => {
        console.error("[webxdc] joinRealtime failed:", err);
      });
      realtimeChannel = Object.freeze({
        setListener(cb) {
          realtimeListener = typeof cb === "function" ? cb : null;
        },
        send(data) {
          if (!active) {
            throw new Error("Realtime channel has been left.");
          }
          if (!(data instanceof Uint8Array)) {
            throw new Error("Realtime data must be a Uint8Array.");
          }
          callHost("sendRealtime", { data: Array.from(data) }).catch((err) => {
            console.error("[webxdc] sendRealtime failed:", err);
          });
        },
        leave() {
          if (!active) return;
          active = false;
          realtimeListener = null;
          realtimeChannel = null;
          callHost("leaveRealtime", {}).catch(() => {});
        },
      });
      return realtimeChannel;
    },
  };

  Object.defineProperty(window, "webxdc", {
    value: Object.freeze(api),
    writable: false,
    configurable: false,
  });
})();
)JS");
	js.replace(u"__SELF_ADDR_B64__"_q, addrB64);
	js.replace(u"__SELF_NAME_B64__"_q, nameB64);
	js.replace(u"__TITLE_B64__"_q, titleB64);
	js.replace(u"__SEND_INTERVAL__"_q, QString::number(std::max(sendUpdateInterval, 1000)));
	js.replace(u"__SEND_MAX_SIZE__"_q, QString::number(std::max(sendUpdateMaxSize, 131072)));
	js.replace(u"__IS_APP_SENDER__"_q, isAppSender ? u"true"_q : u"false"_q);
	js.replace(u"__IS_BROADCAST__"_q, isBroadcast ? u"true"_q : u"false"_q);
	return js.toUtf8();
}

class WebxdcInstance final : public base::has_weak_ptr {
public:
	WebxdcInstance(
		not_null<Window::SessionController*> controller,
		std::shared_ptr<DeltaRpc> rpc,
		int accountId,
		int chatId,
		int msgId)
	: _controller(controller)
	, _rpc(std::move(rpc))
	, _accountId(accountId)
	, _chatId(chatId)
	, _msgId(msgId) {
	}

	~WebxdcInstance() {
		leaveRealtimeIfNeeded();
	}

	[[nodiscard]] int accountId() const { return _accountId; }
	[[nodiscard]] int chatId() const { return _chatId; }
	[[nodiscard]] int msgId() const { return _msgId; }

	// The webview constructor may run nested event loops.
	[[nodiscard]] bool create(
			const QJsonObject &info,
			const QString &selfName,
			const QString &storageDir,
			const QByteArray &storageId,
			Fn<void()> onClosed) {
		_onClosed = std::move(onClosed);
		const auto name = info.value(u"name"_q).toString();
		const auto doc = info.value(u"document"_q).toString();
		const auto title = !doc.isEmpty() && !name.isEmpty()
			? u"%1 - %2"_q.arg(doc, name)
			: (!name.isEmpty() ? name : u"Webxdc App"_q);
		_title = title;
		_webxdcJs = BuildWebxdcJs(
			info.value(u"selfAddr"_q).toString(),
			selfName,
			info.value(u"sendUpdateInterval"_q).toInt(10000),
			info.value(u"sendUpdateMaxSize"_q).toInt(131072),
			info.value(u"isAppSender"_q).toBool(false),
			info.value(u"isBroadcast"_q).toBool(false),
			title);

		Webview::WindowConfig config;
		config.opaqueBg = st::windowBg->c;
		config.storageId = Webview::StorageId{
			.path = storageDir,
			.token = storageId,
		};
		config.dataProtocolOverride = u"webxdc"_q;
		config.mode = Webview::WindowMode::External;
		config.initialSize = QSize(480, 680);

		_window = std::make_unique<Webview::Window>(nullptr, std::move(config));
		if (!_window || !_window->valid()) {
			if (const auto ctrl = _controller.get()) {
				ctrl->showToast(u"WebKitGTK is unavailable; cannot open Webxdc app."_q);
			}
			return false;
		}

		const auto weak = base::make_weak(this);
		_window->initAllFrames(BuildWebRtcBlockerJs());
		_window->setExternalWindowCloseHandler([weak] {
			if (const auto strong = weak.get()) {
				strong->closeNow();
			}
		});
		_window->setNavigationPolicyHandler([weak](QString url, bool newWindow) {
			const auto strong = weak.get();
			if (!strong) {
				return false;
			}
			const auto parsed = QUrl(url);
			const auto scheme = parsed.scheme().toLower();
			if (scheme == u"about"_q || scheme == u"blob"_q) {
				return !newWindow;
			}
#ifdef Q_OS_MAC
			const auto isLocalData = (scheme == u"webxdc"_q);
#else // Q_OS_MAC
			const auto host = parsed.host().toLower();
			const auto isLocalData = (scheme == u"http"_q && host == u"127.0.0.1"_q)
				|| scheme == u"webxdc"_q;
#endif // Q_OS_MAC
			if (isLocalData && !newWindow) {
				return true;
			}
			// Never allow external network navigation inside a Webxdc sandbox.
			if ((scheme == u"http"_q || scheme == u"https"_q) && strong->_controller) {
				const auto ctrl = strong->_controller.get();
				const auto safeUrl = url;
				ctrl->show(Ui::MakeConfirmBox({
					.text = u"Open external link in your browser?\n\n%1"_q.arg(safeUrl),
					.confirmed = [=](Fn<void()> close) {
						close();
						UrlClickHandler::Open(safeUrl);
					},
					.confirmText = u"Open"_q,
				}));
			}
			return false;
		});
		_window->setMessageHandler([weak](const QJsonDocument &doc) {
			if (const auto strong = weak.get()) {
				strong->handleJsMessage(doc.object());
			}
		});
		_window->setDataRequestHandler([weak](Webview::DataRequest request) {
			const auto strong = weak.get();
			if (!strong) {
				return Webview::DataResult::Failed;
			}
			return strong->handleDataRequest(std::move(request));
		});
		return true;
	}

	void focus() {
		if (_window && _window->valid()) {
			_window->focus();
		}
	}

	void navigateHref(const QString &href) {
		if (!_window || !_window->valid()) {
			return;
		}
		const auto base = QUrl(u"https://webxdc.invalid/index.html"_q);
		const auto url = base.resolved(QUrl(href.trimmed()));
		auto target = url.path(QUrl::FullyEncoded);
		if (target.startsWith('/')) {
			target.remove(0, 1);
		}
		if (target.isEmpty()) {
			target = u"index.html"_q;
		}
		if (url.hasQuery()) {
			target += u'?' + url.query(QUrl::FullyEncoded);
		}
		if (url.hasFragment()) {
			target += u'#' + url.fragment(QUrl::FullyEncoded);
		}
		_window->navigateToData(target);
		if (!_detached) {
			_window->focus();
		}
	}

	// After this nothing more is done on behalf of the mini-app.
	void detach() {
		_detached = true;
		leaveRealtimeIfNeeded();
		_onClosed = nullptr;
		invalidate_weak_ptrs(this);
	}

	void hide() {
		if (_window && _window->valid()) {
			_window->setVisible(false);
		}
	}

	void notifyStatusUpdate() {
		if (_window && _window->valid()) {
			_window->eval("window.__webxdcUpdate && window.__webxdcUpdate();");
		}
	}

	void notifyRealtimeData(const QJsonArray &data) {
		if (!_window || !_window->valid() || !_realtimeJoined) {
			return;
		}
		const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
		_window->eval(
			"window.__webxdcRealtimeData && window.__webxdcRealtimeData("
			+ bytes
			+ ");");
	}

private:
	void closeNow() {
		leaveRealtimeIfNeeded();
		const auto cb = std::exchange(_onClosed, {});
		if (cb) {
			cb();
		}
	}

	void leaveRealtimeIfNeeded() {
		if (!_realtimeJoined || !_rpc || !_rpc->running()) {
			_realtimeJoined = false;
			return;
		}
		_realtimeJoined = false;
		_rpc->call(
			u"leave_webxdc_realtime"_q,
			{ _accountId, _msgId },
			[](QJsonObject) {});
	}

	void resolveJs(qint64 callId, bool ok, const QJsonValue &value) {
		if (!_window || !_window->valid()) {
			return;
		}
		QJsonArray args;
		args.append(callId);
		args.append(ok);
		args.append(value);
		const auto json = QJsonDocument(args).toJson(QJsonDocument::Compact);
		// json is "[id,ok,value]"; pass directly via apply.
		_window->eval(
			"window.__webxdcResolve && window.__webxdcResolve.apply(null,"
			+ json
			+ ");");
	}

	Webview::DataResult handleDataRequest(Webview::DataRequest request) {
		const auto path = CleanArchivePath(request.id);
		if (path.isEmpty()) {
			request.done({});
			return Webview::DataResult::Done;
		}
		if (path == u"webxdc.js"_q) {
			auto stream = std::make_unique<Webview::DataStreamFromMemory>(
				_webxdcJs,
				"application/javascript; charset=utf-8");
			const auto size = stream->size();
			request.done({
				.stream = std::move(stream),
				.streamOffset = 0,
				.totalSize = size,
			});
			return Webview::DataResult::Done;
		}
		if (!_rpc || !_rpc->running()) {
			request.done({});
			return Webview::DataResult::Done;
		}
		const auto done = std::move(request.done);
		const auto weak = base::make_weak(this);
		_rpc->call(
			u"get_webxdc_blob"_q,
			{ _accountId, _msgId, path },
			[weak, done = std::move(done), path](QJsonObject reply) mutable {
				if (!weak || HasError(reply) || !reply.value(u"result"_q).isString()) {
					done({});
					return;
				}
				const auto raw = QByteArray::fromBase64(
					reply.value(u"result"_q).toString().toLatin1());
				auto stream = std::make_unique<Webview::DataStreamFromMemory>(
					raw,
					MimeForPath(path));
				const auto size = stream->size();
				done({
					.stream = std::move(stream),
					.streamOffset = 0,
					.totalSize = size,
				});
			});
		return Webview::DataResult::Pending;
	}

	void handleJsMessage(const QJsonObject &msg) {
		const auto type = msg.value(u"type"_q).toString();
		const auto callId = msg.value(u"id"_q).toInteger();
		const auto weak = base::make_weak(this);
		if (!_rpc || !_rpc->running()) {
			resolveJs(callId, false, u"Core RPC is not running."_q);
			return;
		}
		if (type == u"getStatusUpdates"_q) {
			const auto serial = msg.value(u"serial"_q).toInt(0);
			_rpc->call(
				u"get_webxdc_status_updates"_q,
				{ _accountId, _msgId, serial },
				[weak, callId](QJsonObject reply) {
					if (const auto strong = weak.get()) {
						if (HasError(reply)) {
							strong->resolveJs(callId, false, ErrorText(reply));
						} else {
							strong->resolveJs(callId, true, reply.value(u"result"_q));
						}
					}
				});
			return;
		}
		if (type == u"sendStatusUpdate"_q) {
			const auto update = msg.value(u"update"_q).toString();
			const auto descr = msg.value(u"descr"_q).toString();
			_rpc->call(
				u"send_webxdc_status_update"_q,
				{ _accountId, _msgId, update, descr },
				[weak, callId](QJsonObject reply) {
					if (const auto strong = weak.get()) {
						if (HasError(reply)) {
							strong->resolveJs(callId, false, ErrorText(reply));
						} else {
							strong->resolveJs(callId, true, QJsonValue::Null);
						}
					}
				});
			return;
		}
		if (type == u"sendToChat"_q) {
			const auto text = msg.value(u"text"_q).toString();
			QJsonObject data;
			if (!text.isEmpty()) {
				data.insert(u"text"_q, text);
			}
			std::shared_ptr<QTemporaryFile> tempFile;
			if (msg.contains(u"file"_q) && msg.value(u"file"_q).isObject()) {
				const auto fileObj = msg.value(u"file"_q).toObject();
				const auto safeName = QFileInfo(fileObj.value(u"name"_q).toString()).fileName();
				const auto bytes = QByteArray::fromBase64(
					fileObj.value(u"base64"_q).toString().toLatin1());
				const auto ext = QFileInfo(safeName).suffix();
				const auto pattern = QDir::tempPath()
					+ u"/deltagram-webxdc-XXXXXX"_q
					+ (ext.isEmpty() ? QString() : (u"."_q + ext));
				tempFile = std::make_shared<QTemporaryFile>(pattern);
				if (!tempFile->open()
					|| tempFile->write(bytes) != bytes.size()
					|| !tempFile->flush()) {
					resolveJs(callId, false, u"Could not prepare attachment file."_q);
					return;
				}
				data.insert(u"file"_q, tempFile->fileName());
				if (!safeName.isEmpty()) {
					data.insert(u"filename"_q, safeName);
				}
			}
			_rpc->call(
				u"send_msg"_q,
				{ _accountId, _chatId, data },
				[weak, callId, tempFile](QJsonObject reply) {
					(void)tempFile;
					if (const auto strong = weak.get()) {
						if (HasError(reply)) {
							strong->resolveJs(callId, false, ErrorText(reply));
						} else {
							strong->resolveJs(callId, true, QJsonValue::Null);
						}
					}
				});
			return;
		}
		if (type == u"importFiles"_q) {
			const auto extensions = msg.value(u"extensions"_q).toArray();
			const auto multiple = msg.value(u"multiple"_q).toBool(false);
			QStringList patterns;
			for (const auto &ext : extensions) {
				const auto s = ext.toString().trimmed();
				if (!s.isEmpty()) {
					patterns.push_back(s.startsWith('.') ? (u"*"_q + s) : (u"*."_q + s));
				}
			}
			const auto filter = patterns.isEmpty()
				? u"All files (*)"_q
				: u"Files (%1);;All files (*)"_q.arg(patterns.join(' '));
			const auto done = [weak, callId](FileDialog::OpenResult &&res) {
				const auto strong = weak.get();
				if (!strong) {
					return;
				}
				QJsonArray out;
				for (const auto &path : res.paths) {
					QFile file(path);
					if (!file.open(QIODevice::ReadOnly)) {
						continue;
					}
					const auto bytes = file.readAll();
					out.append(QJsonObject{
						{ u"name"_q, QFileInfo(path).fileName() },
						{ u"mime"_q, QString::fromStdString(MimeForPath(path)) },
						{ u"base64"_q, QString::fromLatin1(bytes.toBase64()) },
					});
				}
				strong->resolveJs(callId, true, out);
			};
			const auto cancelled = [weak, callId] {
				if (const auto strong = weak.get()) {
					strong->resolveJs(callId, true, QJsonArray());
				}
			};
			const auto parent = QPointer<QWidget>();
			if (multiple) {
				FileDialog::GetOpenPaths(parent, u"Select files"_q, filter, done, cancelled);
			} else {
				FileDialog::GetOpenPath(parent, u"Select file"_q, filter, done, cancelled);
			}
			return;
		}
		if (type == u"joinRealtime"_q) {
			_realtimeJoined = true;
			_rpc->call(
				u"send_webxdc_realtime_advertisement"_q,
				{ _accountId, _msgId },
				[weak, callId](QJsonObject reply) {
					if (const auto strong = weak.get()) {
						if (HasError(reply)) {
							strong->resolveJs(callId, false, ErrorText(reply));
						} else {
							strong->resolveJs(callId, true, QJsonValue::Null);
						}
					}
				});
			return;
		}
		if (type == u"sendRealtime"_q) {
			if (!_realtimeJoined) {
				resolveJs(callId, false, u"Realtime channel not joined."_q);
				return;
			}
			_rpc->call(
				u"send_webxdc_realtime_data"_q,
				{ _accountId, _msgId, msg.value(u"data"_q).toArray() },
				[weak, callId](QJsonObject reply) {
					if (const auto strong = weak.get()) {
						if (HasError(reply)) {
							strong->resolveJs(callId, false, ErrorText(reply));
						} else {
							strong->resolveJs(callId, true, QJsonValue::Null);
						}
					}
				});
			return;
		}
		if (type == u"leaveRealtime"_q) {
			leaveRealtimeIfNeeded();
			resolveJs(callId, true, QJsonValue::Null);
			return;
		}
		resolveJs(callId, false, u"Unsupported Webxdc command."_q);
	}

	base::weak_ptr<Window::SessionController> _controller;
	std::shared_ptr<DeltaRpc> _rpc;
	int _accountId = 0;
	int _chatId = 0;
	int _msgId = 0;
	QString _title;
	QByteArray _webxdcJs;
	bool _realtimeJoined = false;
	bool _detached = false;
	std::unique_ptr<Webview::Window> _window;
	Fn<void()> _onClosed;
};

struct PendingOpen {
	int chatId = 0;
	int generation = 0;
};

struct StorageRemoval {
	QString root;
	InstanceKey key;
	QByteArray storageId;
};

std::map<InstanceKey, std::unique_ptr<WebxdcInstance>> OpenInstances;
std::vector<std::unique_ptr<WebxdcInstance>> ClosingInstances;
std::vector<StorageRemoval> StorageRemovals;
std::map<InstanceKey, PendingOpen> PendingOpens;
int PendingOpenGeneration = 0;
int InsideWebviewCall = 0;

#ifdef Q_OS_MAC
// The id is taken now, later there may be another folder with this name.
void ScheduleStorageRemoval(const QString &root, InstanceKey key) {
	const auto name = WebxdcFolderName({ key.accountId, key.msgId });
	if (!IsOwnWebxdcFolder(root, name)) {
		return;
	}
	if (const auto id = ReadWebxdcStorageId(root + '/' + name)) {
		StorageRemovals.push_back({
			.root = root,
			.key = key,
			.storageId = *id,
		});
	}
}
#endif // Q_OS_MAC

void RemoveStorages() {
#ifdef Q_OS_MAC
	for (const auto &removal : base::take(StorageRemovals)) {
		const auto root = removal.root;
		const auto id = removal.storageId;
		const auto name = WebxdcFolderName({
			removal.key.accountId,
			removal.key.msgId,
		});
		if (OpenInstances.contains(removal.key)
			|| !OwnsWebxdcStorage(root, name, id)) {
			continue;
		}
		// The folder is the only record of the data, so it has to go last.
		Webview::RemoveStorageDataByToken(id.toStdString(), [=](bool removed) {
			if (removed) {
				RemoveWebxdcFolder(root, name, id);
			}
		});
	}
#endif // Q_OS_MAC
}

void DestroyClosingInstances() {
	Webview::RunWhenBlockingPopupFinished([] {
		if (InsideWebviewCall) {
			return;
		}
		base::take(ClosingInstances);

		// WebKit refuses to remove data that a webview still uses.
		RemoveStorages();
	});
}

// Keeps all instances alive while one of them may run a nested loop.
template <typename Callback>
void CallWebview(Callback &&callback) {
	++InsideWebviewCall;
	callback();
	--InsideWebviewCall;
	DestroyClosingInstances();
}

void Navigate(not_null<WebxdcInstance*> instance, const QString &href) {
	CallWebview([&] {
		instance->navigateHref(href);
	});
}

void CloseInstances(Fn<bool(InstanceKey, int chatId)> filter) {
	for (auto i = begin(PendingOpens); i != end(PendingOpens);) {
		if (filter(i->first, i->second.chatId)) {
			i = PendingOpens.erase(i);
		} else {
			++i;
		}
	}
	for (auto i = begin(OpenInstances); i != end(OpenInstances);) {
		if (filter(i->first, i->second->chatId())) {
			i->second->detach();
			if (InsideWebviewCall || Webview::InsideBlockingPopup()) {
				i->second->hide();
			}
			ClosingInstances.push_back(std::move(i->second));
			i = OpenInstances.erase(i);
		} else {
			++i;
		}
	}
	DestroyClosingInstances();
}

void CloseFromCallback(InstanceKey key) {
	const auto i = OpenInstances.find(key);
	if (i == end(OpenInstances)) {
		return;
	}
	i->second->detach();
	ClosingInstances.push_back(std::move(i->second));
	OpenInstances.erase(i);

	// The webview backend is still on the stack here.
	crl::on_main([] {
		DestroyClosingInstances();
	});
}

} // namespace

int RequestWebxdcOpen(int accountId, int chatId, int msgId) {
	const auto generation = ++PendingOpenGeneration;
	PendingOpens[InstanceKey{ accountId, msgId }] = {
		.chatId = chatId,
		.generation = generation,
	};
	return generation;
}

void OpenWebxdc(
		not_null<Window::SessionController*> controller,
		int accountId,
		int chatId,
		int msgId,
		const QString &href,
		int request) {
	if (accountId <= 0 || msgId <= 0 || Core::App().passcodeLocked()) {
		return;
	}
	const auto key = InstanceKey{ accountId, msgId };
	if (request) {
		const auto i = PendingOpens.find(key);
		if (i == end(PendingOpens) || i->second.generation != request) {
			return;
		}
	}
	if (const auto it = OpenInstances.find(key); it != OpenInstances.end()) {
		PendingOpens.erase(key);
		if (!href.isEmpty()) {
			Navigate(it->second.get(), href);
		} else {
			it->second->focus();
		}
		return;
	}
	const auto rpc = SharedRpc();
	if (!rpc || !rpc->running()) {
		controller->showToast(u"Core backend is not running."_q);
		return;
	}
	const auto weakCtrl = base::make_weak(controller.get());
	const auto generation = request
		? request
		: RequestWebxdcOpen(accountId, chatId, msgId);
	const auto finishPending = [=] {
		const auto i = PendingOpens.find(key);
		if (i == end(PendingOpens) || i->second.generation != generation) {
			return;
		}
		PendingOpens.erase(i);
	};
	const auto stillWanted = [=, current = CaptureAccountGuard()] {
		const auto i = PendingOpens.find(key);
		return (i != end(PendingOpens))
			&& (i->second.generation == generation)
			&& current
			&& current()
			&& rpc->running()
			&& !Core::App().passcodeLocked();
	};
	CallOwnedDeltaRpc(
		rpc,
		u"get_webxdc_info"_q,
		{ accountId, msgId },
		[=](QJsonObject infoReply) {
			const auto ctrl = weakCtrl.get();
			if (!ctrl || !stillWanted()) {
				finishPending();
				return;
			}
			if (HasError(infoReply)) {
				finishPending();
				ctrl->showToast(ErrorText(infoReply));
				return;
			}
			const auto info = infoReply.value(u"result"_q).toObject();
			CallOwnedDeltaRpc(
				rpc,
				u"get_config"_q,
				{ accountId, u"displayname"_q },
				[=](QJsonObject cfgReply) {
					const auto ctrl = weakCtrl.get();
					if (!ctrl || !stillWanted()) {
						finishPending();
						return;
					}
					if (const auto it = OpenInstances.find(key); it != OpenInstances.end()) {
						finishPending();
						if (href.isEmpty()) {
							it->second->focus();
						} else {
							Navigate(it->second.get(), href);
						}
						return;
					}
					const auto selfName = HasError(cfgReply)
						? QString()
						: cfgReply.value(u"result"_q).toString();
					const auto root = WebxdcStorageRoot(rpc);
					const auto name = WebxdcFolderName({ accountId, msgId });
					const auto dir = root + '/' + name;
					auto ready = QDir().mkpath(dir);
					auto storageId = QByteArray();
#ifdef Q_OS_MAC
					if (ready && IsOwnWebxdcFolder(root, name)) {
						storageId = ResolveWebxdcStorageId(dir).value_or(
							QByteArray());
					}
					ready = !storageId.isEmpty();
#endif // Q_OS_MAC
					if (!ready) {
						finishPending();
						ctrl->showToast(u"Could not open the storage of this app, so it was not started."_q);
						return;
					}
					auto instance = std::make_unique<WebxdcInstance>(
						ctrl, rpc, accountId, chatId, msgId);
					auto created = false;
					CallWebview([&] {
						created = instance->create(
							info,
							selfName,
							dir,
							storageId,
							[key] { CloseFromCallback(key); });
					});

					// Anything could happen in a nested event loop.
					const auto wanted = created
						&& stillWanted()
						&& !OpenInstances.contains(key);
					finishPending();
					if (!wanted) {
						instance->detach();
						return;
					}
					const auto raw = instance.get();
					OpenInstances.emplace(key, std::move(instance));
					Navigate(raw, href);
				});
		});
}

void NotifyWebxdcStatusUpdate(int accountId, int msgId, int statusUpdateSerial) {
	(void)statusUpdateSerial;
	const auto it = OpenInstances.find(InstanceKey{ accountId, msgId });
	if (it != OpenInstances.end()) {
		it->second->notifyStatusUpdate();
	}
}

void NotifyWebxdcRealtimeData(int accountId, int msgId, const QJsonArray &data) {
	const auto it = OpenInstances.find(InstanceKey{ accountId, msgId });
	if (it != OpenInstances.end()) {
		it->second->notifyRealtimeData(data);
	}
}

void NotifyWebxdcInstanceDeleted(int accountId, int msgId) {
	if (accountId <= 0 || msgId <= 0) {
		return;
	}
	CloseInstances([=](InstanceKey key, int) {
		return (key.accountId == accountId) && (key.msgId == msgId);
	});
#ifdef Q_OS_MAC
	if (const auto rpc = SharedRpc()) {
		ScheduleStorageRemoval(
			WebxdcStorageRoot(rpc),
			{ accountId, msgId });
		DestroyClosingInstances();
	}
#endif // Q_OS_MAC
}

void NotifyWebxdcChatDeleted(int accountId, int chatId) {
	if (accountId <= 0 || chatId <= 0) {
		return;
	}
	CloseInstances([=](InstanceKey key, int keyChatId) {
		return (key.accountId == accountId) && (keyChatId == chatId);
	});
	CleanupWebxdcStorage(SharedRpc());
}

void CloseWebxdcForAccount(int accountId) {
	CloseInstances([=](InstanceKey key, int) {
		return (key.accountId == accountId);
	});
}

void CloseAllWebxdc() {
	CloseInstances([](InstanceKey, int) { return true; });
}

void CleanupWebxdcStorage(std::shared_ptr<DeltaRpc> rpc) {
#ifdef Q_OS_MAC
	if (!rpc || !rpc->running()) {
		return;
	}
	const auto root = WebxdcStorageRoot(rpc);
	struct Stored {
		std::vector<int> msgIds;
		std::map<int, QByteArray> storageIds;
	};
	auto stored = std::map<int, Stored>();
	const auto names = QDir(root).entryList(
		QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
	for (const auto &name : names) {
		const auto key = ParseWebxdcFolderName(name);
		if (!key || !IsOwnWebxdcFolder(root, name)) {
			continue;
		}
		if (const auto id = ReadWebxdcStorageId(root + '/' + name)) {
			auto &entry = stored[key->accountId];
			entry.msgIds.push_back(key->msgId);
			entry.storageIds.emplace(key->msgId, *id);
		}
	}
	for (const auto &[accountId, entry] : stored) {
		auto list = QJsonArray();
		for (const auto msgId : entry.msgIds) {
			list.append(msgId);
		}
		// WHY: Core answers with an empty list for a removed profile. Only
		// the folder is captured: dropping the last reference to the rpc
		// inside of its own reply handler would destroy it there.
		rpc->call(
			u"get_existing_msg_ids"_q,
			{ accountId, list },
			[=, accountId = accountId, entry = entry](QJsonObject reply) {
				const auto missing = WebxdcMissingMessages(
					reply,
					entry.msgIds);
				if (!missing) {
					return;
				}
				for (const auto msgId : *missing) {
					StorageRemovals.push_back({
						.root = root,
						.key = { accountId, msgId },
						.storageId = entry.storageIds.at(msgId),
					});
				}
				DestroyClosingInstances();
			});
	}
#endif // Q_OS_MAC
}

} // namespace Delta
