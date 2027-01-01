// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "webview/webview_interface.h"

#include "webview/webview_data_stream.h"

#include "rpl/variable.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJniObject>
#include <QtCore/QPointer>
#include <QtCore/QSemaphore>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtCore/QUuid>
#include <QtGui/QWindow>
#include <QtWidgets/QWidget>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>

namespace Webview {
namespace {

constexpr auto kBrowser = "org/deltagram/android/EmbeddedBrowser";

QString StorageHash(const std::string &key) {
	return QString::fromLatin1(QCryptographicHash::hash(
		QByteArray::fromStdString(key),
		QCryptographicHash::Sha256).toHex().left(40));
}

QString LocalOrigin(const QString &hash) {
	return u"https://"_q + hash + u".deltagram.invalid"_q;
}

struct Resource {
	std::unique_ptr<DataStream> stream;
	jlong remaining = 0;
};

struct PendingResource {
	QSemaphore ready;
	std::atomic<bool> complete = false;
	DataResponse response;
};

class AndroidBrowser;
std::map<jlong, AndroidBrowser*> Browsers;
std::mutex LocalResourceMutex;
std::map<jlong, LocalResourceHandler> LocalResources;
jlong NextBrowser = 0;

LocalResourceHandler FindLocalResourceHandler(jlong id) {
	std::lock_guard lock(LocalResourceMutex);
	const auto i = LocalResources.find(id);
	return (i != LocalResources.end()) ? i->second : LocalResourceHandler();
}

template <typename Callback>
void WithBrowser(jlong id, Callback callback) {
	if (auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [id, callback = std::move(callback)]() mutable {
			const auto i = Browsers.find(id);
			if (i != Browsers.end()) {
				callback(*i->second);
			}
		}, Qt::QueuedConnection);
	}
}

class AndroidBrowser final : public QObject, public Interface {
public:
	explicit AndroidBrowser(Config config)
	: _config(std::move(config))
	, _id(++NextBrowser)
	, _offline(_config.dataProtocolOverride == "webxdc")
	, _separateWindow(_offline && _config.mode == WindowMode::External)
	, _storage(StorageHash(_config.userDataToken.empty()
		? GenerateStorageToken()
		: _config.userDataToken))
	, _origin(LocalOrigin(_storage)) {
		Browsers.emplace(_id, this);
		if (_offline && _config.localResourceHandler) {
			std::lock_guard lock(LocalResourceMutex);
			LocalResources.emplace(_id, std::move(_config.localResourceHandler));
		}
	}

	~AndroidBrowser() override {
		{
			std::lock_guard lock(LocalResourceMutex);
			LocalResources.erase(_id);
		}
		Browsers.erase(_id);
		delete _container.data();
		withView([separate = _separateWindow](const QJniObject &view) {
			view.callMethod<void>(separate ? "destroyWindowBrowser" : "destroyBrowser");
		});
	}

	bool initialize() {
		const auto activity = QNativeInterface::QAndroidApplication::context();
		if (!activity.isValid() || !_config.restrictedOrigin.empty()) {
			return false;
		}
		auto view = QJniObject();
		QNativeInterface::QAndroidApplication::runOnAndroidMainThread([&] {
			view = QJniObject(
				kBrowser,
				"(Landroid/app/Activity;JLjava/lang/String;Ljava/lang/String;ZZ)V",
				activity.object(),
				_id,
				QJniObject::fromString(_origin).object(),
				QJniObject::fromString(_config.userDataToken.empty() ? QString() : _storage).object(),
				jboolean(_offline),
				jboolean(_config.allowThirdPartyCookies));
		}).waitForFinished();
		if (!view.isValid()) {
			return false;
		}
		_view = view;
		if (_separateWindow) {
			_view.callMethod<void>("setWindowTitle", _config.externalTitle);
			setOpaqueBg(_config.opaqueBg);
			return true;
		}
		const auto window = QWindow::fromWinId(reinterpret_cast<WId>(_view.object()));
		if (!window) {
			return false;
		}
		_container = QWidget::createWindowContainer(window, _config.parent);
		_container->installEventFilter(this);
		if (_config.initialSize.isValid()) {
			_container->resize(_config.initialSize);
		}
		if (_config.mode == WindowMode::External) {
			_container->showFullScreen();
		}
		setOpaqueBg(_config.opaqueBg);
		return true;
	}

	void navigate(std::string url) override {
		withView([url = QString::fromStdString(url), separate = _separateWindow](
				const QJniObject &view) {
			view.callMethod<void>(separate ? "openInWindow" : "open", url);
		});
	}

	void navigateToData(std::string id) override {
		const auto path = QString::fromStdString(id);
		navigate((_origin + u"/"_q + path).toStdString());
	}

	void loadHtml(std::string html, std::string base) override {
		if (_offline) {
			return;
		}
		withView([data = QString::fromStdString(html), url = QString::fromStdString(base)](
				const QJniObject &view) {
			view.callMethod<void>(
				"loadDataWithBaseURL",
				url,
				data,
				u"text/html"_q,
				u"UTF-8"_q,
				QString());
		});
	}

	void reload() override {
		withView([separate = _separateWindow](const QJniObject &view) {
			view.callMethod<void>(separate ? "reloadWindow" : "reload");
		});
	}

	void init(std::string js) override {
		startupScript(std::move(js), true);
	}

	void initAllFrames(std::string js) override {
		startupScript(std::move(js), false);
	}

	void eval(std::string js) override {
		withView([js = QString::fromStdString(js), separate = _separateWindow](
				const QJniObject &view) {
			view.callMethod<void>(separate ? "evaluateInWindow" : "evaluate", js);
		});
	}

	void focus() override {
		withView([separate = _separateWindow](const QJniObject &view) {
			if (separate) {
				view.callMethod<void>("focusWindow");
			} else {
				view.callMethod<jboolean>("requestFocus");
			}
		});
	}

	void setOpaqueBg(QColor color) override {
		withView([argb = jint(color.rgba()), separate = _separateWindow](
				const QJniObject &view) {
			view.callMethod<void>(separate ? "setWindowBackground" : "setBackgroundColor", argb);
		});
	}

	void setInputBlocked(bool blocked) override {
		withView([blocked, separate = _separateWindow](const QJniObject &view) {
			view.callMethod<void>(
				separate ? "setWindowInputBlocked" : "setInputBlocked",
				jboolean(blocked));
		});
	}

	void setVisible(bool visible) override {
		if (_separateWindow) {
			withView([visible](const QJniObject &view) {
				view.callMethod<void>("setWindowVisible", jboolean(visible));
			});
		} else if (_container) {
			_container->setVisible(visible);
		}
	}

	QWidget *widget() override { return _container.data(); }
	void refreshNavigationHistoryState() override {}

	rpl::producer<NavigationHistoryState> navigationHistoryState() override {
		return _navigation.value();
	}

	bool allowsNavigation(QString url) const {
		return _config.navigationPolicyHandler
			? _config.navigationPolicyHandler(url.toStdString(), false)
			: true;
	}

	void deliver(QString text, QString origin) {
		if (_config.messageHandler) {
			_config.messageHandler({ text.toStdString(), origin.toStdString() });
		}
	}

	void started() {
		if (_config.navigationStartHandler) {
			_config.navigationStartHandler();
		}
	}

	void windowClosed() {
		if (_config.externalWindowCloseHandler) {
			_config.externalWindowCloseHandler();
		}
	}

	void finished(bool success, NavigationHistoryState state) {
		_navigation = std::move(state);
		if (_config.navigationDoneHandler) {
			_config.navigationDoneHandler(success);
		}
	}

	void request(DataRequest request) {
		const auto done = request.done;
		const auto result = _config.dataRequestHandler
			? _config.dataRequestHandler(std::move(request))
			: DataResult::Failed;
		if (result == DataResult::Failed) {
			done({});
		}
	}

	void requestPermission(jlong id, PermissionType type) {
		const auto finish = [view = _view, id](bool allowed) {
			QNativeInterface::QAndroidApplication::runOnAndroidMainThread([=] {
				view.callMethod<void>("finishPermission", id, jboolean(allowed));
			});
		};
		if (!_offline && _config.permissionHandler) {
			_config.permissionHandler(type, finish);
		} else {
			finish(false);
		}
	}

protected:
	bool eventFilter(QObject *object, QEvent *event) override {
		if (object == _container && event->type() == QEvent::Close
			&& _config.externalWindowCloseHandler) {
			const auto close = _config.externalWindowCloseHandler;
			QMetaObject::invokeMethod(this, close, Qt::QueuedConnection);
		}
		return false;
	}


private:
	template <typename Callback>
	void withView(Callback callback) const {
		if (_view.isValid() && _separateWindow) {
			callback(_view);
		} else if (_view.isValid()) {
			QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
				[view = _view, callback = std::move(callback)] { callback(view); });
		}
	}

	void startupScript(std::string js, bool topOnly) {
		withView([js = QString::fromStdString(js), topOnly, separate = _separateWindow](
				const QJniObject &view) {
			view.callMethod<void>(
				separate ? "startWindowScript" : "addStartupScript",
				js,
				jboolean(topOnly));
		});
	}

	Config _config;
	jlong _id = 0;
	bool _offline = false;
	bool _separateWindow = false;
	QString _storage;
	QString _origin;
	QJniObject _view;
	QPointer<QWidget> _container;
	rpl::variable<NavigationHistoryState> _navigation;
};

} // namespace

Available Availability() {
	const auto activity = QNativeInterface::QAndroidApplication::context();
	auto supported = false;
	if (activity.isValid()) {
		QNativeInterface::QAndroidApplication::runOnAndroidMainThread([&] {
			supported = QJniObject::callStaticMethod<jboolean>(kBrowser, "supported");
		}).waitForFinished();
	}
	return {
		.error = supported ? Available::Error::None : Available::Error::NoWebKitGTK,
		.customSchemeRequests = supported,
		.customRangeRequests = supported,
	};
}

bool HiddenSupported() { return false; }
bool SupportsEmbedAfterCreate() { return true; }
bool SeparateStorageIdSupported() {
	auto supported = false;
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([&] {
		supported = QJniObject::callStaticMethod<jboolean>(kBrowser, "separateStorageSupported");
	}).waitForFinished();
	return supported;
}

std::unique_ptr<Interface> CreateInstance(Config config) {
	if (config.mode == WindowMode::Hidden || !Supported()) {
		return nullptr;
	}
	auto result = std::make_unique<AndroidBrowser>(std::move(config));
	return result->initialize() ? std::move(result) : nullptr;
}

std::string GenerateStorageToken() {
	return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
}

void ClearStorageDataByToken(const std::string &token) {
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([storage = StorageHash(token)] {
		QJniObject::callStaticMethod<void>(kBrowser, "clearLocalStorage", LocalOrigin(storage), storage);
	});
}

void RemoveStorageDataByToken(
		const std::string &token,
		std::function<bool()> allowed,
		std::function<void(bool)> done) {
	if (!allowed()) {
		done(false);
		return;
	}
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([
		storage = StorageHash(token),
		done = std::move(done)
	] {
		const auto removed = QJniObject::callStaticMethod<jboolean>(
			kBrowser, "removeWebxdcStorage", storage);
		if (const auto app = QCoreApplication::instance()) {
			QMetaObject::invokeMethod(app, [done, removed] {
				done(removed);
			}, Qt::QueuedConnection);
		}
	});
}

bool DeferTemporaryStorageRemoval(const QString &) { return false; }
void ClearStaleTemporaryStorage() {}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_checkPermission(
		JNIEnv *, jclass, jlong token, jlong id, jint type) {
	if (type >= 0 && type <= int(PermissionType::Geolocation)) {
		WithBrowser(token, [=](AndroidBrowser &view) {
			view.requestPermission(id, PermissionType(type));
		});
	}
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_delivered(
		JNIEnv *, jclass, jlong token, jstring text, jstring origin) {
	WithBrowser(token, [text = QJniObject(text).toString(),
			origin = QJniObject(origin).toString()](AndroidBrowser &view) {
		view.deliver(text, origin);
	});
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_deltagram_android_EmbeddedBrowser_allowNavigation(
		JNIEnv *, jclass, jlong token, jstring url) {
	struct Decision {
		QSemaphore ready;
		bool allowed = false;
	};
	const auto decision = std::make_shared<Decision>();
	WithBrowser(token, [decision, url = QJniObject(url).toString()](
			AndroidBrowser &view) {
		decision->allowed = view.allowsNavigation(url);
		decision->ready.release();
	});
	return decision->ready.tryAcquire(1, 2000) && decision->allowed;
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_externalNavigation(
		JNIEnv *, jclass, jlong token, jstring url) {
	WithBrowser(token, [url = QJniObject(url).toString()](AndroidBrowser &view) {
		view.allowsNavigation(url);
	});
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_notifyWindowClosed(
		JNIEnv *, jclass, jlong token) {
	WithBrowser(token, [](AndroidBrowser &view) { view.windowClosed(); });
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_started(
		JNIEnv *, jclass, jlong token) {
	WithBrowser(token, [](AndroidBrowser &view) { view.started(); });
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_finished(
		JNIEnv *, jclass, jlong token, jboolean success, jstring url,
		jstring title, jboolean backward, jboolean forward) {
	WithBrowser(token, [success, state = NavigationHistoryState{
		.url = QJniObject(url).toString().toStdString(),
		.title = QJniObject(title).toString().toStdString(),
		.canGoBack = bool(backward),
		.canGoForward = bool(forward),
	}](AndroidBrowser &view) mutable {
		view.finished(success, std::move(state));
	});
}

extern "C" JNIEXPORT jobject JNICALL
Java_org_deltagram_android_EmbeddedBrowser_openResource(
		JNIEnv *env, jclass, jlong token, jstring path, jstring range) {
	auto request = DataRequest();
	const auto encodedPath = QJniObject(path).toString();
	const auto requestedRange = QJniObject(range).toString().toStdString();
	const auto partial = !requestedRange.empty();
	if (partial) {
		ParseRangeHeaderFor(request, requestedRange);
	}
	const auto offset = request.offset;
	const auto limit = request.limit;
	auto response = DataResponse();
	if (const auto local = FindLocalResourceHandler(token)) {
		response = local(encodedPath.mid(1).toStdString());
	} else {
		auto app = QCoreApplication::instance();
		if (!app || QThread::currentThread() == app->thread()) {
			return nullptr;
		}
		auto pending = std::make_shared<PendingResource>();
		request.id = QUrl::fromPercentEncoding(encodedPath.toUtf8())
			.mid(1).toStdString();
		request.done = [pending](DataResponse response) {
			if (!pending->complete.exchange(true)) {
				pending->response = std::move(response);
				pending->ready.release();
			}
		};
		QMetaObject::invokeMethod(app, [token, request = std::move(request)]() mutable {
			const auto i = Browsers.find(token);
			if (i == Browsers.end()) {
				request.done({});
			} else {
				i->second->request(std::move(request));
			}
		}, Qt::QueuedConnection);
		if (!pending->ready.tryAcquire(1, 15000)) {
			return nullptr;
		}
		response = std::move(pending->response);
	}
	auto [stream, streamOffset, total] = std::move(response);
	if (!stream || offset < streamOffset) {
		return nullptr;
	}
	const auto relativeOffset = offset - streamOffset;
	const auto available = stream->size() - relativeOffset;
	if (available < 0 || (partial && available == 0)
		|| (relativeOffset && stream->seek(SEEK_SET, relativeOffset) != relativeOffset)) {
		return nullptr;
	}
	const auto length = (limit > 0) ? std::min(limit, available) : available;
	const auto mime = QString::fromStdString(stream->mime());
	auto resource = std::make_unique<Resource>(Resource{
		std::move(stream), jlong(length),
	});
	const auto object = QJniObject(
		"org/deltagram/android/EmbeddedBrowser$Resource",
		"(JLjava/lang/String;JJJZ)V",
		reinterpret_cast<jlong>(resource.get()),
		QJniObject::fromString(mime).object(),
		jlong(offset),
		jlong(length),
		jlong(total > 0 ? total : offset + available),
		jboolean(partial));
	if (!object.isValid()) {
		return nullptr;
	}
	const auto local = env->NewLocalRef(object.object());
	if (local) {
		resource.release();
	}
	return local;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_deltagram_android_EmbeddedBrowser_readResource(
		JNIEnv *env, jclass, jlong handle, jbyteArray buffer, jint offset, jint count) {
	const auto resource = reinterpret_cast<Resource*>(handle);
	const auto amount = std::min<jlong>({ count, resource->remaining, 64 * 1024 });
	if (amount <= 0) {
		return -1;
	}
	auto chunk = QByteArray(qsizetype(amount), Qt::Uninitialized);
	const auto read = resource->stream->read(chunk.data(), amount);
	if (read <= 0 || read > amount) {
		return -1;
	}
	env->SetByteArrayRegion(buffer, offset, jint(read),
		reinterpret_cast<const jbyte*>(chunk.constData()));
	resource->remaining -= read;
	return jint(read);
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_EmbeddedBrowser_closeResource(
		JNIEnv *, jclass, jlong handle) {
	delete reinterpret_cast<Resource*>(handle);
}

} // namespace Webview
