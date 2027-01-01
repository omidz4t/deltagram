#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

// JSON-RPC client for Chatmail Core. Runs embedded in-process via
// libdeltachat.so by default, or against an explicit subprocess when given a
// binary path (used by mock/unit tests).
class DeltaRpc final : public QObject {
public:
	using Callback = std::function<void(QJsonObject)>;

	explicit DeltaRpc(QObject *parent = nullptr);
	~DeltaRpc();

	void start(const QString &program, const QString &accountsPath);
	void stop();

	[[nodiscard]] bool running() const;
	[[nodiscard]] bool embedded() const;
#ifdef Q_OS_ANDROID
	using WebxdcBlobReader
		= std::function<std::optional<QByteArray>(const QString &)>;
	[[nodiscard]] WebxdcBlobReader webxdcBlobReader(int accountId, int msgId) const;
#endif // Q_OS_ANDROID
	[[nodiscard]] QString accountsPath() const {
		return _accountsPath;
	}

	void call(const QString &method, const QJsonArray &params, Callback done,
		int timeoutMs = -1);

	void setEventHandler(Callback handler);

	// Headless JSON-RPC stdio server powered by the same in-process
	// libdeltachat.so (used by --bundle-rpc diagnostics).
	static int RunStdioServer(int argc, char *argv[]);

private:
	struct EmbeddedState;
	class DispatchGuard;
	friend void CallOwnedDeltaRpc(std::shared_ptr<DeltaRpc>, const QString &,
		const QJsonArray &, Callback, int);
	void deferOwnedRelease(std::shared_ptr<DeltaRpc> rpc);
	void startEmbedded(const QString &libraryHint, const QString &accountsPath);
	void stopEmbedded();
	void sendEmbedded(const QByteArray &bytes);
	void onEmbeddedReady(quint64 gen);
	void onEmbeddedResponse(quint64 gen, const QByteArray &line);
	void onEmbeddedFailed(quint64 gen, const QString &reason);
	void onReadyRead();
	void drainBuffer();
	void onFinished(int exitCode, QProcess::ExitStatus status);
	void failPending(const QString &reason);
	void handleLine(const QByteArray &line);
	void failTransport(const QString &reason);

	QProcess _process;
	QString _accountsPath;
	std::shared_ptr<EmbeddedState> _embedded;
	quint64 _embeddedGen = 0;
	QByteArray _buffer;
	QByteArray _stderrTail;
	std::vector<QByteArray> _queuedWrites;
	quint64 _nextId = 1;
	struct Pending {
		Callback done;
		QTimer *timer = nullptr;
	};
	QHash<quint64, Pending> _pending;
	Callback _onEvent;
	QTimer *_startup = nullptr;
	bool _stopping = false;
	bool _failed = false;
	bool _drainScheduled = false;
	int _activeDispatches = 0;
	std::vector<std::shared_ptr<DeltaRpc>> _releaseWhenIdle;
};

// Retain an unparented shared RPC through its terminal callback. Release it on
// an application turn with no active RPC dispatch, including nested loops.
void CallOwnedDeltaRpc(
	std::shared_ptr<DeltaRpc> rpc,
	const QString &method,
	const QJsonArray &params,
	DeltaRpc::Callback done,
	int timeoutMs = -1);
