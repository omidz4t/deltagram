#include "delta_rpc.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#if defined(Q_OS_UNIX)
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/prctl.h>
#endif

using namespace Qt::StringLiterals;

namespace {

struct EmbeddedApi {
	using AccountsNewFn = const void* (*)(const char *dir, int writable);
	using AccountsStopIoFn = void (*)(const void *accounts);
	using AccountsUnrefFn = void (*)(const void *accounts);
	using JsonRpcInitFn = void* (*)(const void *accounts);
	using JsonRpcRequestFn = void (*)(void *rpc, const char *request);
	using JsonRpcNextResponseFn = char* (*)(void *rpc);
	using JsonRpcBlockingCallFn = char* (*)(void *rpc, const char *input);
	using JsonRpcUnrefFn = void (*)(void *rpc);
	using StrUnrefFn = void (*)(char *str);

	void *handle = nullptr;
	AccountsNewFn accountsNew = nullptr;
	AccountsStopIoFn accountsStopIo = nullptr;
	AccountsUnrefFn accountsUnref = nullptr;
	JsonRpcInitFn jsonrpcInit = nullptr;
	JsonRpcRequestFn jsonrpcRequest = nullptr;
	JsonRpcNextResponseFn jsonrpcNextResponse = nullptr;
	JsonRpcBlockingCallFn jsonrpcBlockingCall = nullptr;
	JsonRpcUnrefFn jsonrpcUnref = nullptr;
	StrUnrefFn strUnref = nullptr;
#ifdef Q_OS_ANDROID
	void *(*getAccount)(const void *, uint32_t) = nullptr;
	void (*contextUnref)(void *) = nullptr;
	void *(*getMessage)(void *, uint32_t) = nullptr;
	void (*messageUnref)(void *) = nullptr;
	char *(*getWebxdcBlob)(const void *, const char *, size_t *) = nullptr;
#endif // Q_OS_ANDROID

	[[nodiscard]] bool valid() const {
		return handle
			&& accountsNew
			&& accountsStopIo
			&& accountsUnref
			&& jsonrpcInit
			&& jsonrpcRequest
			&& jsonrpcNextResponse
			&& jsonrpcBlockingCall
			&& jsonrpcUnref
			&& strUnref;
	}
};

[[nodiscard]] QString ExecutableDir() {
	if (QCoreApplication::instance()) {
		return QCoreApplication::applicationDirPath();
	}
#if defined(__linux__)
	char buf[4096];
	const auto n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (n > 0 && n < static_cast<ssize_t>(sizeof(buf))) {
		buf[n] = '\0';
		return QFileInfo(QString::fromUtf8(buf)).absolutePath();
	}
#endif
	return {};
}

[[nodiscard]] bool LoadEmbeddedApi(
		const QString &hint,
		EmbeddedApi &out,
		QString &error) {
#if !defined(Q_OS_UNIX)
	Q_UNUSED(hint);
	Q_UNUSED(out);
	error = u"Embedded Core library loading is only supported on Unix."_s;
	return false;
#else
	static std::mutex cacheMutex;
	static EmbeddedApi cached;
	std::lock_guard lock(cacheMutex);
	if (cached.valid()) {
		out = cached;
		return true;
	}

	QStringList candidates;
	const auto addUnique = [&](const QString &path) {
		if (!path.isEmpty() && !candidates.contains(path)) {
			candidates.push_back(path);
		}
	};
	if (hint.endsWith(u".so"_s)) {
		addUnique(hint);
	}
	addUnique(qEnvironmentVariable("DELTAGRAM_CORE_LIB"));
	addUnique(qEnvironmentVariable("DELTA_CORE_LIB"));
	const auto exeDir = ExecutableDir();
	if (!exeDir.isEmpty()) {
		for (const auto &rel : {
				u"/libdeltachat.so"_s,
				u"/telegram-lib/libdeltachat.so"_s,
				u"/../telegram-lib/libdeltachat.so"_s }) {
			const auto full = QFileInfo(exeDir + rel).absoluteFilePath();
			if (QFileInfo::exists(full)) {
				addUnique(full);
			}
		}
	}
	addUnique(u"libdeltachat.so"_s);

	QString lastError;
	void *handle = nullptr;
	for (const auto &candidate : candidates) {
		const auto utf8 = candidate.toUtf8();
		handle = ::dlopen(utf8.constData(), RTLD_LAZY | RTLD_LOCAL);
		if (handle) {
			break;
		}
		if (const auto dlerr = ::dlerror()) {
			lastError = QString::fromUtf8(dlerr);
		}
	}
	if (!handle) {
		error = lastError.isEmpty()
			? u"Could not load libdeltachat.so"_s
			: u"Could not load libdeltachat.so: "_s + lastError;
		return false;
	}

	EmbeddedApi api;
	api.handle = handle;
	const auto resolve = [&](const char *symbol, auto &target) -> bool {
		::dlerror();
		void *ptr = ::dlsym(handle, symbol);
		if (!ptr) {
			const auto dlerr = ::dlerror();
			error = u"Missing Core symbol %1%2"_s
				.arg(QString::fromLatin1(symbol))
				.arg(dlerr ? (u": "_s + QString::fromUtf8(dlerr)) : QString());
			return false;
		}
		target = reinterpret_cast<std::decay_t<decltype(target)>>(ptr);
		return true;
	};
	if (!resolve("dc_accounts_new", api.accountsNew)
		|| !resolve("dc_accounts_stop_io", api.accountsStopIo)
		|| !resolve("dc_accounts_unref", api.accountsUnref)
		|| !resolve("dc_jsonrpc_init", api.jsonrpcInit)
		|| !resolve("dc_jsonrpc_request", api.jsonrpcRequest)
		|| !resolve("dc_jsonrpc_next_response", api.jsonrpcNextResponse)
		|| !resolve("dc_jsonrpc_blocking_call", api.jsonrpcBlockingCall)
		|| !resolve("dc_jsonrpc_unref", api.jsonrpcUnref)
		|| !resolve("dc_str_unref", api.strUnref)) {
		return false;
	}
#ifdef Q_OS_ANDROID
	if (!resolve("dc_accounts_get_account", api.getAccount)
		|| !resolve("dc_context_unref", api.contextUnref)
		|| !resolve("dc_get_msg", api.getMessage)
		|| !resolve("dc_msg_unref", api.messageUnref)
		|| !resolve("dc_msg_get_webxdc_blob", api.getWebxdcBlob)) {
		return false;
	}
#endif // Q_OS_ANDROID
	cached = api;
	out = api;
	return true;
#endif
}

[[nodiscard]] bool ShouldUseEmbedded(const QString &program) {
	return program.isEmpty()
		|| program == u"embedded"_s
		|| program.endsWith(u".so"_s);
}

void EnsurePrivateAccountsDir(const QString &accountsPath) {
	QDir().mkpath(accountsPath);
#if defined(Q_OS_UNIX)
	const auto utf8 = accountsPath.toUtf8();
	::chmod(utf8.constData(), 0700);
#endif
}

constexpr auto kWakeupRequest =
	R"({"jsonrpc":"2.0","id":0,"method":"get_system_info","params":[]})";

} // namespace

struct DeltaRpc::EmbeddedState final {
	EmbeddedApi api;
	std::mutex mutex;
	const void *accounts = nullptr;
	void *rpc = nullptr;
	bool ready = false;
	std::atomic<bool> stopped{false};
	std::vector<QByteArray> queued;
	std::thread worker;
};

#ifdef Q_OS_ANDROID
DeltaRpc::WebxdcBlobReader DeltaRpc::webxdcBlobReader(
		int accountId,
		int msgId) const {
	const auto state = _embedded;
	if (!state || accountId <= 0 || msgId <= 0) {
		return {};
	}
	const auto &api = state->api;
	auto context = std::unique_ptr<void, decltype(api.contextUnref)>(
		nullptr,
		api.contextUnref);
	{
		std::lock_guard lock(state->mutex);
		if (!state->ready || state->stopped.load(std::memory_order_acquire)) {
			return {};
		}
		context.reset(api.getAccount(state->accounts, uint32_t(accountId)));
	}
	if (!context) {
		return {};
	}
	const auto message = api.getMessage(context.get(), uint32_t(msgId));
	if (!message) {
		return {};
	}
	return [message = std::shared_ptr<void>(message, api.messageUnref),
			read = api.getWebxdcBlob,
			free = api.strUnref,
			owner = std::weak_ptr(state)](const QString &path)
			-> std::optional<QByteArray> {
		const auto state = owner.lock();
		if (!state || state->stopped.load(std::memory_order_acquire)) {
			return std::nullopt;
		}
		auto size = size_t(0);
		const auto data = std::unique_ptr<char, decltype(free)>(
			read(message.get(), path.toUtf8().constData(), &size),
			free);
		if (!data || size > size_t(std::numeric_limits<qsizetype>::max())) {
			return std::nullopt;
		}
		return QByteArray(data.get(), qsizetype(size));
	};
}
#endif // Q_OS_ANDROID

class DeltaRpc::DispatchGuard final {
public:
	explicit DispatchGuard(DeltaRpc *rpc) : _rpc(rpc) {
		++_rpc->_activeDispatches;
	}
	~DispatchGuard() {
		if (--_rpc->_activeDispatches) return;
		auto owners = std::exchange(_rpc->_releaseWhenIdle, {});
		for (auto &owner : owners) {
			_rpc->deferOwnedRelease(std::move(owner));
		}
	}
	DispatchGuard(const DispatchGuard &) = delete;
	DispatchGuard &operator=(const DispatchGuard &) = delete;

private:
	DeltaRpc *_rpc;
};

DeltaRpc::DeltaRpc(QObject *parent)
: QObject(parent)
, _process(this) {
	connect(&_process, &QProcess::readyReadStandardOutput, this, [this] {
		onReadyRead();
	});
#if defined(Q_OS_UNIX)
	_process.setChildProcessModifier([] {
		// Core creates account data, backup archives and temporary databases.
		// Apply privacy to this child without changing the GUI process mask.
		::umask(S_IRWXG | S_IRWXO);
#if defined(__linux__)
		prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
	});
#endif
	_startup = new QTimer(this);
	_startup->setSingleShot(true);
	connect(_startup, &QTimer::timeout, this, [this] {
		failTransport(u"rpc server startup timed out"_s);
	});
	connect(&_process, &QProcess::started, this, [this] {
		const auto dispatch = DispatchGuard(this);
		_startup->stop();
		auto queued = std::exchange(_queuedWrites, {});
		for (const auto &frame : queued) {
			if (!running()) {
				return;
			}
			if (_process.write(frame) != frame.size()) {
				failTransport(u"Could not write RPC request; outcome may be unknown."_s);
				return;
			}
		}
	});
	connect(&_process, &QProcess::readyReadStandardError, this, [this] {
		const auto text = _process.readAllStandardError();
		if (!text.isEmpty()) {
			_stderrTail = (_stderrTail + text).right(4000);
			fprintf(stderr, "[deltachat-rpc-server] %s", text.constData());
		}
	});
	connect(&_process, &QProcess::finished, this, [this](
			int code,
			QProcess::ExitStatus status) {
		onFinished(code, status);
	});
	connect(&_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
		if (_stopping) {
			return;
		}
		const auto err = _process.readAllStandardError();
		auto reason = _process.errorString();
		if (!err.isEmpty()) {
			reason += u"\n"_s + QString::fromUtf8(err);
		}
		failTransport(reason);
	});
}

DeltaRpc::~DeltaRpc() {
	stop();
}

void DeltaRpc::start(const QString &program, const QString &accountsPath) {
	const auto dispatch = DispatchGuard(this);
	stop();
	_stopping = false;
	_failed = false;
	_accountsPath = accountsPath;
	_buffer.clear();
	_stderrTail.clear();
	_queuedWrites.clear();
	if (ShouldUseEmbedded(program)) {
		startEmbedded(program, accountsPath);
		return;
	}
	const auto loader = qEnvironmentVariable("DELTA_RPC_LDSO");
	const auto libraryPath = qEnvironmentVariable("DELTA_RPC_LIB");
	const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
	const auto isBundled = !appDir.isEmpty()
		&& QDir::cleanPath(program).startsWith(appDir + '/');
	if (!loader.isEmpty() && isBundled) {
		_process.setProgram(loader);
		_process.setArguments({
			u"--library-path"_s,
			libraryPath,
			program,
		});
	} else {
		_process.setProgram(program);
		_process.setArguments({});
	}
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.remove(u"LD_LIBRARY_PATH"_s);
	env.insert(u"DC_ACCOUNTS_PATH"_s, accountsPath);
	_process.setProcessEnvironment(env);
	_process.setProcessChannelMode(QProcess::SeparateChannels);
	_startup->start(15000);
	_process.start();
}

void DeltaRpc::startEmbedded(
		const QString &libraryHint,
		const QString &accountsPath) {
	EnsurePrivateAccountsDir(accountsPath);
	auto state = std::make_shared<EmbeddedState>();
	_embedded = state;
	const auto gen = ++_embeddedGen;
	const auto pathUtf8 = accountsPath.toUtf8();
	const auto guard = QPointer<DeltaRpc>(this);
	_startup->start(15000);
	state->worker = std::thread([state, libraryHint, pathUtf8, guard, gen]() {
		EmbeddedApi api;
		QString loadError;
		if (!LoadEmbeddedApi(libraryHint, api, loadError)) {
			if (!state->stopped.load(std::memory_order_acquire) && guard) {
				QMetaObject::invokeMethod(
					guard,
					[guard, gen, loadError] {
						if (guard) {
							guard->onEmbeddedFailed(gen, loadError);
						}
					},
					Qt::QueuedConnection);
			}
			return;
		}
		{
			std::lock_guard lock(state->mutex);
			state->api = api;
		}
		if (state->stopped.load(std::memory_order_acquire)) {
			return;
		}
		const void *accounts = api.accountsNew(pathUtf8.constData(), 1);
		if (!accounts) {
			if (!state->stopped.load(std::memory_order_acquire) && guard) {
				QMetaObject::invokeMethod(
					guard,
					[guard, gen] {
						if (guard) {
							guard->onEmbeddedFailed(
								gen,
								u"Could not open Core accounts directory."_s);
						}
					},
					Qt::QueuedConnection);
			}
			return;
		}
		if (state->stopped.load(std::memory_order_acquire)) {
			api.accountsStopIo(accounts);
			api.accountsUnref(accounts);
			return;
		}
		void *rpc = api.jsonrpcInit(accounts);
		if (!rpc) {
			api.accountsStopIo(accounts);
			api.accountsUnref(accounts);
			if (!state->stopped.load(std::memory_order_acquire) && guard) {
				QMetaObject::invokeMethod(
					guard,
					[guard, gen] {
						if (guard) {
							guard->onEmbeddedFailed(
								gen,
								u"Could not initialize embedded Core JSON-RPC."_s);
						}
					},
					Qt::QueuedConnection);
			}
			return;
		}
		{
			std::lock_guard lock(state->mutex);
			if (state->stopped.load(std::memory_order_acquire)) {
				state->queued.clear();
				// Release lock before tearing down Core objects.
			} else {
				state->accounts = accounts;
				state->rpc = rpc;
				state->ready = true;
				auto queued = std::exchange(state->queued, {});
				for (const auto &frame : queued) {
					api.jsonrpcRequest(rpc, frame.constData());
				}
			}
		}
		if (state->stopped.load(std::memory_order_acquire)) {
			api.accountsStopIo(accounts);
			api.jsonrpcUnref(rpc);
			api.accountsUnref(accounts);
			return;
		}
		if (guard) {
			QMetaObject::invokeMethod(
				guard,
				[guard, gen] {
					if (guard) {
						guard->onEmbeddedReady(gen);
					}
				},
				Qt::QueuedConnection);
		}
		while (!state->stopped.load(std::memory_order_acquire)) {
			char *raw = api.jsonrpcNextResponse(rpc);
			if (!raw) {
				break;
			}
			if (state->stopped.load(std::memory_order_acquire)) {
				api.strUnref(raw);
				break;
			}
			QByteArray line(raw);
			api.strUnref(raw);
			if (guard && !line.isEmpty()) {
				QMetaObject::invokeMethod(
					guard,
					[guard, gen, line = std::move(line)] {
						if (guard) {
							guard->onEmbeddedResponse(gen, line);
						}
					},
					Qt::QueuedConnection);
			}
		}
		{
			std::lock_guard lock(state->mutex);
			state->ready = false;
			state->rpc = nullptr;
			state->accounts = nullptr;
		}
		api.accountsStopIo(accounts);
		api.jsonrpcUnref(rpc);
		api.accountsUnref(accounts);
		if (!state->stopped.load(std::memory_order_acquire) && guard) {
			QMetaObject::invokeMethod(
				guard,
				[guard, gen] {
					if (guard) {
						guard->onEmbeddedFailed(
							gen,
							u"Embedded Core session closed unexpectedly."_s);
					}
				},
				Qt::QueuedConnection);
		}
	});
}

void DeltaRpc::stopEmbedded() {
	auto state = std::exchange(_embedded, nullptr);
	if (!state) {
		return;
	}
	++_embeddedGen;
	state->stopped.store(true, std::memory_order_release);
	{
		std::lock_guard lock(state->mutex);
		state->queued.clear();
		if (state->ready && state->rpc) {
			state->api.jsonrpcRequest(state->rpc, kWakeupRequest);
		}
	}
	if (state->worker.joinable()) {
		state->worker.join();
	}
}

void DeltaRpc::sendEmbedded(const QByteArray &bytes) {
	if (!_embedded) {
		failTransport(u"rpc server is not running"_s);
		return;
	}
	std::lock_guard lock(_embedded->mutex);
	if (_embedded->stopped.load(std::memory_order_acquire)) {
		return;
	}
	if (!_embedded->ready || !_embedded->rpc) {
		_embedded->queued.push_back(bytes);
		return;
	}
	_embedded->api.jsonrpcRequest(_embedded->rpc, bytes.constData());
}

void DeltaRpc::onEmbeddedReady(quint64 gen) {
	if (gen != _embeddedGen || _stopping || _failed || !_embedded) {
		return;
	}
	_startup->stop();
}

void DeltaRpc::onEmbeddedResponse(quint64 gen, const QByteArray &line) {
	if (gen != _embeddedGen || _stopping || _failed || !_embedded) {
		return;
	}
	const auto dispatch = DispatchGuard(this);
	handleLine(line);
}

void DeltaRpc::onEmbeddedFailed(quint64 gen, const QString &reason) {
	if (gen != _embeddedGen || _stopping || _failed) {
		return;
	}
	failTransport(reason);
}

void DeltaRpc::stop() {
	const auto dispatch = DispatchGuard(this);
	_stopping = true;
	_startup->stop();
	_queuedWrites.clear();
	failPending(u"rpc stopped"_s);
	stopEmbedded();
	if (_process.state() == QProcess::NotRunning) {
		return;
	}
	_process.terminate();
	if (!_process.waitForFinished(2000)) {
		_process.kill();
		_process.waitForFinished(1000);
	}
}

bool DeltaRpc::running() const {
	return !_stopping
		&& !_failed
		&& (_embedded != nullptr || _process.state() != QProcess::NotRunning);
}

bool DeltaRpc::embedded() const {
	return _embedded != nullptr;
}

void DeltaRpc::setEventHandler(Callback handler) {
	_onEvent = std::move(handler);
}

void DeltaRpc::call(
		const QString &method,
		const QJsonArray &params,
		Callback done,
		int timeoutMs) {
	const auto dispatch = DispatchGuard(this);
	if (!running()) {
		QJsonObject error{{u"message"_s, u"rpc server is not running"_s}};
		if (done) {
			done(QJsonObject{{u"error"_s, error}});
		}
		return;
	}
	const auto id = _nextId++;
	const auto longRunning = method == u"get_next_event"_s
		|| method == u"get_next_event_batch"_s
		|| method == u"provide_backup"_s
		|| method == u"get_backup_qr"_s
		|| method == u"get_backup"_s
		|| method == u"import_backup"_s
		|| method == u"export_backup"_s
		|| method == u"configure"_s
		|| method == u"init_transports"_s
		|| method == u"add_transport"_s
		|| method == u"add_transport_from_qr"_s
		|| method == u"secure_join"_s
		|| method == u"download_full_message"_s;
	const auto timeout = timeoutMs >= 0 ? timeoutMs : longRunning ? 0 : 120000;
	auto timer = static_cast<QTimer*>(nullptr);
	if (timeout > 0) {
		timer = new QTimer(this);
		timer->setSingleShot(true);
		connect(timer, &QTimer::timeout, this, [this] {
			failTransport(u"RPC timed out; outcome may be unknown. Restart to reconnect."_s);
		});
		timer->start(timeout);
	}
	_pending.insert(id, Pending{ std::move(done), timer });
	QJsonObject request{
		{u"jsonrpc"_s, u"2.0"_s},
		{u"id"_s, static_cast<qint64>(id)},
		{u"method"_s, method},
		{u"params"_s, params},
	};
	const auto bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
	if (_embedded) {
		sendEmbedded(bytes);
		return;
	}
	const auto frame = bytes + '\n';
	if (_process.state() == QProcess::Starting) {
		_queuedWrites.push_back(frame);
		return;
	}
	if (_process.write(frame) != frame.size()) {
		failTransport(u"Could not write RPC request; outcome may be unknown."_s);
	}
}

void DeltaRpc::onReadyRead() {
	_buffer.append(_process.readAllStandardOutput());
	if (_failed || _stopping) return;
	drainBuffer();
}

void DeltaRpc::drainBuffer() {
	_drainScheduled = false;
	if (_failed || _stopping || _buffer.isEmpty()) return;
	const auto dispatch = DispatchGuard(this);
	QElapsedTimer budget;
	budget.start();
	qsizetype offset = 0;
	while (offset < _buffer.size()) {
		const auto cut = _buffer.indexOf('\n', offset);
		if (cut < 0) {
			break;
		}
		const auto line = _buffer.mid(offset, cut - offset);
		offset = cut + 1;
		if (!line.trimmed().isEmpty()) {
			handleLine(line);
			if (_failed || _stopping) {
				_buffer.clear();
				return;
			}
		}
		if (budget.elapsed() >= 8 && offset < _buffer.size()
				&& _buffer.indexOf('\n', offset) >= 0) {
			_buffer.remove(0, offset);
			if (!_drainScheduled) {
				_drainScheduled = true;
				QTimer::singleShot(0, this, &DeltaRpc::drainBuffer);
			}
			return;
		}
	}
	if (offset > 0) {
		_buffer.remove(0, offset);
	}
}

void DeltaRpc::handleLine(const QByteArray &line) {
	QJsonParseError parseError;
	const auto doc = QJsonDocument::fromJson(line, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		failTransport(u"malformed rpc line"_s);
		return;
	}
	const auto obj = doc.object();
	if (!obj.contains(u"id"_s)) {
		if (_onEvent) {
			_onEvent(obj);
		}
		return;
	}
	if (!obj.value(u"id"_s).isDouble()
		|| (obj.contains(u"result"_s) == obj.contains(u"error"_s))
		|| (obj.contains(u"error"_s) && !obj.value(u"error"_s).isObject())) {
		failTransport(u"malformed rpc response"_s);
		return;
	}
	const auto id = static_cast<quint64>(obj.value(u"id"_s).toInteger());
	const auto pending = _pending.take(id);
	if (pending.timer) {
		pending.timer->stop();
		pending.timer->deleteLater();
	}
	if (pending.done) {
		pending.done(obj);
	}
}

void DeltaRpc::onFinished(int exitCode, QProcess::ExitStatus status) {
	const auto dispatch = DispatchGuard(this);
	auto reason = (status == QProcess::CrashExit)
		? u"rpc server crashed"_s
		: u"rpc server exited (%1)"_s.arg(exitCode);
	const auto stderrText = QString::fromUtf8(_stderrTail).trimmed();
	if (!stderrText.isEmpty()) {
		reason += u": "_s + stderrText.right(300);
	}
	if (_stopping) {
		failPending(reason);
		return;
	}
	failTransport(reason);
}

void DeltaRpc::failTransport(const QString &reason) {
	const auto dispatch = DispatchGuard(this);
	if (_failed || _stopping) return;
	_failed = true;
	_startup->stop();
	stopEmbedded();
	if (_process.state() != QProcess::NotRunning) _process.kill();
	failPending(reason);
	if (_onEvent) _onEvent(QJsonObject{{u"error"_s,
		QJsonObject{{u"message"_s, reason}}}});
}

int DeltaRpc::RunStdioServer(int argc, char *argv[]) {
	EmbeddedApi api;
	QString loadError;
	if (!LoadEmbeddedApi({}, api, loadError)) {
		std::fprintf(stderr, "%s\n", loadError.toUtf8().constData());
		return 1;
	}
	if (argc >= 1 && std::strcmp(argv[0], "--version") == 0) {
#if defined(Q_OS_UNIX)
		char tmpl[] = "/tmp/deltagram-ver-XXXXXX";
		char *dir = ::mkdtemp(tmpl);
		if (!dir) {
			std::fprintf(stderr, "Could not create temp dir\n");
			return 1;
		}
		const void *accounts = api.accountsNew(dir, 1);
		void *rpc = accounts ? api.jsonrpcInit(accounts) : nullptr;
		int code = 1;
		if (rpc) {
			if (char *raw = api.jsonrpcBlockingCall(
					rpc,
					R"({"jsonrpc":"2.0","id":1,"method":"get_system_info","params":[]})")) {
				const auto doc = QJsonDocument::fromJson(QByteArray(raw));
				api.strUnref(raw);
				const auto version = doc.object()
					.value(u"result"_s).toObject()
					.value(u"deltachat_core_version"_s).toString();
				if (!version.isEmpty()) {
					std::fprintf(stderr, "%s\n", version.toUtf8().constData());
					code = 0;
				}
			}
			api.accountsStopIo(accounts);
			api.jsonrpcUnref(rpc);
		}
		if (accounts) {
			api.accountsUnref(accounts);
		}
		QDir(QString::fromUtf8(dir)).removeRecursively();
		return code;
#else
		return 1;
#endif
	}

	const auto accountsPath = qEnvironmentVariable(
		"DC_ACCOUNTS_PATH",
		u"accounts"_s);
	EnsurePrivateAccountsDir(accountsPath);
	const auto pathUtf8 = accountsPath.toUtf8();
	const void *accounts = api.accountsNew(pathUtf8.constData(), 1);
	if (!accounts) {
		std::fprintf(stderr, "Could not open accounts directory: %s\n", pathUtf8.constData());
		return 1;
	}
	void *rpc = api.jsonrpcInit(accounts);
	if (!rpc) {
		api.accountsStopIo(accounts);
		api.accountsUnref(accounts);
		std::fprintf(stderr, "Could not initialize Core JSON-RPC\n");
		return 1;
	}

	std::atomic<bool> stopped{false};
	std::thread writer([&] {
		while (!stopped.load(std::memory_order_acquire)) {
			char *raw = api.jsonrpcNextResponse(rpc);
			if (!raw) {
				break;
			}
			if (stopped.load(std::memory_order_acquire)) {
				api.strUnref(raw);
				break;
			}
			const auto len = std::strlen(raw);
			std::fwrite(raw, 1, len, stdout);
			std::fputc('\n', stdout);
			std::fflush(stdout);
			api.strUnref(raw);
		}
	});

	std::string line;
	while (std::getline(std::cin, line)) {
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		if (!line.empty()) {
			api.jsonrpcRequest(rpc, line.c_str());
		}
	}

	stopped.store(true, std::memory_order_release);
	api.jsonrpcRequest(rpc, kWakeupRequest);
	if (writer.joinable()) {
		writer.join();
	}
	api.accountsStopIo(accounts);
	api.jsonrpcUnref(rpc);
	api.accountsUnref(accounts);
	return 0;
}

void DeltaRpc::failPending(const QString &reason) {
	_queuedWrites.clear();
	const auto pending = std::exchange(_pending, {});
	QJsonObject error{{u"message"_s, reason}};
	const auto envelope = QJsonObject{{u"error"_s, error}};
	for (const auto &request : pending) {
		if (request.timer) {
			request.timer->stop();
			request.timer->deleteLater();
		}
		if (request.done) {
			request.done(envelope);
		}
	}
}

void DeltaRpc::deferOwnedRelease(std::shared_ptr<DeltaRpc> rpc) {
	QTimer::singleShot(0, QCoreApplication::instance(), [rpc = std::move(rpc)]() mutable {
		if (rpc->_activeDispatches) {
			// Another response/error callback may have entered a nested loop
			// before this queued release. Requeue only after dispatch unwinds.
			const auto raw = rpc.get();
			raw->_releaseWhenIdle.push_back(std::move(rpc));
		}
	});
}

void CallOwnedDeltaRpc(
		std::shared_ptr<DeltaRpc> rpc,
		const QString &method,
		const QJsonArray &params,
		DeltaRpc::Callback done,
		int timeoutMs) {
	if (!rpc || rpc->parent() || !QCoreApplication::instance()) {
		if (done) done(QJsonObject{{u"error"_s,
			QJsonObject{{u"message"_s, u"RPC is not available."_s}}}});
		return;
	}
	const auto raw = rpc.get();
	raw->call(method, params,
		[rpc = std::move(rpc), done = std::move(done)](QJsonObject reply) mutable {
			if (done) done(std::move(reply));
			const auto raw = rpc.get();
			raw->deferOwnedRelease(std::move(rpc));
		}, timeoutMs);
}
