/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_webxdc.h"

#include "delta/core_accounts_path.h"
#include "delta/delta_bridge.h"
#include "delta/delta_rpc.h"
#include "delta/webxdc_send.h"
#include "delta/webxdc_storage.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/widgets/labels.h"
#include "webview/webview_data_stream_memory.h"
#include "webview/webview_dialog.h"
#include "webview/webview_embed.h"
#include "webview/webview_interface.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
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

constexpr auto kMaxEncodedFileSize = 100 * 1024 * 1024;
constexpr auto kMaxSendRefusals = 3;

struct SendRequest {
	QString text;
	QString shownText;
	QString fileName;
	QByteArray fileContent;
	bool hasFile = false;
};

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

void FillSendBox(
		not_null<Ui::GenericBox*> box,
		const QString &appName,
		const QString &senderName,
		const WebxdcDestination &chat,
		const SendRequest &request,
		Fn<void(bool)> done) {
	struct State {
		Fn<void(bool)> done;
		bool agreed = false;
	};
	const auto state = std::make_shared<State>();
	state->done = std::move(done);
	const auto finish = [=] {
		if (const auto callback = base::take(state->done)) {
			callback(state->agreed);
		}
	};
	const auto addText = [&](const QString &text) {
		const auto label = box->addRow(
			object_ptr<Ui::FlatLabel>(box, text, st::boxLabel),
			st::boxRowPadding + QMargins(0, 0, 0, st::boxRowPadding.left() / 2));
		label->setBreakEverywhere(true);
	};

	box->setTitle(rpl::single(u"Send this message?"_q));
	addText(u"The mini-app \"%1\" wants to send a message as \"%2\" to %3."_q.arg(
		WebxdcShownName(appName),
		WebxdcShownName(senderName),
		WebxdcDestinationText(chat)));
	if (request.hasFile) {
		const auto extension = WebxdcFileExtension(request.fileName);
		addText(u"File: \"%1\""_q.arg(request.fileName));
		addText(u"File type: %1, size: %2"_q.arg(
			extension.isEmpty() ? u"unknown"_q : extension,
			Ui::FormatSizeText(request.fileContent.size())));
	}
	if (!request.text.isEmpty()) {
		// The text goes last, so nothing in it can pose as our own words.
		addText(u"Text:"_q);
		addText(request.shownText);
	}
	box->addButton(rpl::single(u"Send"_q), [=] {
		state->agreed = true;
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
	box->boxClosing() | rpl::on_next(finish, box->lifetime());
	box->lifetime().add(finish);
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

// Only one question in the whole application, so they can't be stacked.
int SendQuestionId = 0;
int SendQuestionAutoIncrement = 0;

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
		_appName = name.isEmpty() ? u"Webxdc App"_q : name;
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
		_window->setNavigationStartHandler([weak] {
			if (const auto strong = weak.get()) {
				strong->cancelSendQuestion(true);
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
		if (_sendBox) {
			if (const auto controller = _controller.get()) {
				controller->window().activate();
			}
		} else if (_window && _window->valid()) {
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
		cancelSendQuestion(false);
	}

	// The window that a mini-app was opened from may be closed already.
	void setController(not_null<Window::SessionController*> controller) {
		_controller = controller;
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

	// Returns an error text for a request that can't be shown to the user.
	[[nodiscard]] static QString ParseSendRequest(
			const QJsonObject &msg,
			SendRequest &request) {
		request.text = msg.value(u"text"_q).toString();
		const auto shown = WebxdcShownText(request.text);
		if (!shown) {
			return u"The text is too long to be shown to the user."_q;
		}
		request.shownText = *shown;
		if (msg.contains(u"file"_q)) {
			const auto file = msg.value(u"file"_q).toObject();
			const auto encoded = file.value(u"base64"_q);
			const auto name = WebxdcFileName(
				file.value(u"name"_q).toString());
			if (!name || !encoded.isString()) {
				return u"The file needs a plain name and content."_q;
			}
			request.hasFile = true;
			request.fileName = *name;
			const auto string = encoded.toString();
			if (string.size() > kMaxEncodedFileSize) {
				return u"The file is too large."_q;
			}
			const auto bytes = string.simplified().remove(
				QChar(' ')).toLatin1();
			auto decoded = QByteArray::fromBase64Encoding(
				bytes,
				QByteArray::AbortOnBase64DecodingErrors);
			if (!decoded) {
				return u"The file content is not valid base64."_q;
			}
			request.fileContent = std::move(decoded.decoded);
		}
		return (request.hasFile || !request.text.isEmpty())
			? QString()
			: u"The message needs text or a file."_q;
	}

	void requestSend(qint64 callId, const QJsonObject &msg) {
		if (SendQuestionId) {
			resolveJs(callId, false, u"Another message is waiting."_q);
			return;
		}
		const auto request = std::make_shared<SendRequest>();
		const auto error = ParseSendRequest(msg, *request);
		if (!error.isEmpty()) {
			resolveJs(callId, false, error);
			return;
		} else if (_sendRefusals >= kMaxSendRefusals) {
			// Refused without a question, the mini-app must not notice.
			if (_controller) {
				_controller->showToast(u"\"%1\" was not allowed to send a message. Open it again to be asked."_q.arg(
					WebxdcShownName(_appName)));
			}
			resolveJs(callId, true, QJsonValue::Null);
			return;
		}
		const auto id = ++SendQuestionAutoIncrement;
		SendQuestionId = _sendQuestionId = id;
		_sendCallId = callId;
		_sendAsked = false;

		const auto weak = base::make_weak(this);
		const auto allowed = Fn<WebxdcInstance*()>([
			=,
			current = CaptureAccountGuard()
		] {
			const auto strong = weak.get();
			return (strong
				&& current
				&& current()
				&& strong->_rpc->running()
				&& !Core::App().passcodeLocked())
				? strong
				: nullptr;
		});
		const auto fail = [=](const QString &error) {
			const auto strong = weak.get();
			if (strong && strong->_sendQuestionId == id) {
				strong->finishSendQuestion();
				strong->resolveJs(callId, false, error);
			}
		};
		const auto waiting = [=] {
			const auto strong = allowed();
			return (strong && strong->_sendQuestionId == id)
				? strong
				: nullptr;
		};
		_rpc->call(
			u"get_full_chat_by_id"_q,
			{ _accountId, _chatId },
			[=](QJsonObject reply) {
				const auto strong = waiting();
				const auto chat = strong
					? ParseWebxdcDestination(reply, strong->_chatId)
					: std::nullopt;
				if (!chat) {
					fail(u"This chat can't take a message now."_q);
					return;
				}
				strong->lookupSender([=, chat = *chat](
						std::optional<QString> sender) {
					const auto strong = waiting();
					if (!strong || !sender) {
						fail(u"The profile can't send now."_q);
						return;
					} else if (!strong->_controller) {
						fail(u"Open the app again from its chat."_q);
						return;
					}
					strong->askToSend(*sender, chat, *request, allowed);
				});
			});
	}

	// The name of the profile, or its address if it has no name.
	void lookupSender(Fn<void(std::optional<QString>)> done) {
		const auto weak = base::make_weak(this);
		_rpc->call(
			u"get_config"_q,
			{ _accountId, u"displayname"_q },
			[=](QJsonObject reply) {
				const auto strong = weak.get();
				const auto name = ParseWebxdcSenderName(reply);
				if (!strong || !name || !name->isEmpty()) {
					done(strong ? name : std::nullopt);
					return;
				}
				strong->_rpc->call(
					u"list_transports"_q,
					{ strong->_accountId },
					[=](QJsonObject reply) {
						done(ParseWebxdcSenderAddress(reply));
					});
			});
	}

	void askToSend(
			const QString &senderName,
			const WebxdcDestination &chat,
			const SendRequest &request,
			Fn<WebxdcInstance*()> allowed) {
		const auto id = _sendQuestionId;
		const auto weak = base::make_weak(this);
		const auto controller = _controller;
		const auto closed = [=](bool agreed) {
			const auto strong = weak.get();
			if (!strong || strong->_sendQuestionId != id) {
				return;
			}
			const auto callId = strong->_sendCallId;
			strong->_sendRefusals = agreed ? 0 : (strong->_sendRefusals + 1);
			strong->finishSendQuestion();
			strong->showAgain();

			// The same answer for both decisions, as the webxdc spec asks.
			strong->resolveJs(callId, true, QJsonValue::Null);
			if (agreed) {
				const auto failed = [=](const QString &error) {
					if (const auto strong = controller.get()) {
						strong->showToast(
							u"The message was not sent. "_q + error);
					}
				};
				strong->sendAgreed(chat, request, allowed, failed);
			}
		};

		// The question is in the main window, so nothing may cover it.
		_sendAsked = true;
		hide();
		controller->window().activate();
		_sendBox = controller->show(Box(
			FillSendBox,
			_appName,
			senderName,
			chat,
			request,
			Fn<void(bool)>(closed)));
	}

	// Checks that everything is still as it was shown to the user.
	void sendAgreed(
			const WebxdcDestination &shown,
			const SendRequest &request,
			Fn<WebxdcInstance*()> allowed,
			Fn<void(const QString &)> failed) {
		if (!allowed()) {
			failed(u"The profile is not available."_q);
			return;
		}
		const auto msgId = _msgId;
		_rpc->call(
			u"get_existing_msg_ids"_q,
			{ _accountId, QJsonArray{ msgId } },
			[=](QJsonObject reply) {
				const auto strong = allowed();
				const auto missing = WebxdcMissingMessages(
					reply,
					{ msgId });
				if (!strong || !missing || !missing->empty()) {
					failed(u"The app is not available."_q);
					return;
				}
				strong->_rpc->call(
					u"get_full_chat_by_id"_q,
					{ strong->_accountId, strong->_chatId },
					[=](QJsonObject reply) {
						const auto strong = allowed();
						const auto chat = ParseWebxdcDestination(
							reply,
							shown.chatId);
						if (!strong || chat != shown) {
							failed(u"The chat has changed."_q);
							return;
						}
						strong->sendNow(request, failed);
					});
			});
	}

	void sendNow(
			const SendRequest &request,
			Fn<void(const QString &)> failed) {
		auto data = QJsonObject();
		if (!request.text.isEmpty()) {
			data.insert(u"text"_q, request.text);
		}
		auto file = std::shared_ptr<QTemporaryFile>();
		if (request.hasFile) {
			const auto extension = WebxdcFileExtension(request.fileName);
			file = std::make_shared<QTemporaryFile>(QDir::tempPath()
				+ u"/deltagram-webxdc-XXXXXX"_q
				+ (extension.isEmpty()
					? QString()
					: (u"."_q + extension)));
			if (!file->open()
				|| file->write(request.fileContent)
					!= request.fileContent.size()
				|| !file->flush()) {
				failed(u"Could not prepare the file."_q);
				return;
			}
			data.insert(u"file"_q, file->fileName());
			data.insert(u"filename"_q, request.fileName);
		}
		_rpc->call(
			u"send_msg"_q,
			{ _accountId, _chatId, data },
			[=](QJsonObject reply) {
				if (file) {
					file->close();
				}
				if (HasError(reply)) {
					failed(ErrorText(reply));
				}
			});
	}

	void finishSendQuestion() {
		if (_sendQuestionId && SendQuestionId == _sendQuestionId) {
			SendQuestionId = 0;
		}
		_sendQuestionId = 0;
		_sendBox = nullptr;
	}

	void cancelSendQuestion(bool returnToApp) {
		if (!_sendQuestionId) {
			return;
		}
		const auto box = _sendBox;
		finishSendQuestion();
		if (returnToApp) {
			// Once asked, only the user may know how it ended.
			if (_sendAsked) {
				showAgain();
				resolveJs(_sendCallId, true, QJsonValue::Null);
			} else {
				resolveJs(_sendCallId, false, u"The page has changed."_q);
			}
		}
		if (box) {
			box->closeBox();
		}
	}

	void showAgain() {
		if (_window && _window->valid()) {
			_window->setVisible(true);
			_window->focus();
		}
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
			requestSend(callId, msg);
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
	QString _appName;
	base::weak_qptr<Ui::BoxContent> _sendBox;
	int _sendQuestionId = 0;
	qint64 _sendCallId = 0;
	bool _sendAsked = false;
	int _sendRefusals = 0;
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
		it->second->setController(controller);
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
						it->second->setController(ctrl);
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
