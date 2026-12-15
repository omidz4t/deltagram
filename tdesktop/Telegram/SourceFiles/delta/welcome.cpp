/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/welcome.h"
#include "delta/delta_core_manager.h"

#include "ui/ui_utility.h"

#include "delta/account_inventory.h"
#include "delta/core_accounts_path.h"
#include "delta/startup_state.h"
#include "delta/profile_setup_actions.h"
#include "delta/profile_setup_avatar.h"
#include "delta/backend_choice.h"
#include "delta/delta_boxes.h"
#include "delta/delta_bridge.h"

#include "base/weak_qptr.h"
#include "boxes/abstract_box.h"
#include "core/click_handler_types.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "main/backend_startup.h"
#include "main/main_account.h"
#include "settings/settings_common.h"
#include "window/window_controller.h"
#include "ui/boxes/confirm_box.h"
#include "ui/controls/userpic_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/number_input.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_connection_box.h"
#include "styles/style_intro.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_userpic_button.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include <QBuffer>
#include <QByteArray>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QFileDialog>
#include <QLockFile>

#ifndef Q_OS_WIN
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif // !Q_OS_WIN
#include <cerrno>
#include <memory>

namespace {

const auto kPrivacyUrl = u"https://delta.chat/gdpr"_q;
const auto kRelaysUrl = u"https://chatmail.at/relays"_q;

enum class CoreProxyType {
	Socks5,
	Http,
	Https,
	Shadowsocks,
};

struct CoreProxyOption {
	CoreProxyType type;
	QString name;
	QString scheme;
	int defaultPort;
};

const auto kCoreProxyOptions = std::array{
	CoreProxyOption{ CoreProxyType::Socks5, u"SOCKS5"_q, u"socks5"_q, 1080 },
	CoreProxyOption{ CoreProxyType::Http, u"HTTP CONNECT"_q, u"http"_q, 80 },
	CoreProxyOption{ CoreProxyType::Https, u"HTTPS CONNECT"_q, u"https"_q, 443 },
	CoreProxyOption{ CoreProxyType::Shadowsocks, u"Shadowsocks"_q, u"ss"_q, 0 },
};

[[nodiscard]] QString CoreProxyLabel(const QString &link) {
	const auto url = QUrl(link, QUrl::StrictMode);
	for (const auto &option : kCoreProxyOptions) {
		if (!url.isValid() || option.scheme != url.scheme()) {
			continue;
		}
		// Legacy Shadowsocks links encode credentials in the apparent host.
		if (option.type == CoreProxyType::Shadowsocks && url.userName().isEmpty()) {
			return option.name;
		}
		const auto address = url.adjusted(QUrl::RemoveUserInfo).authority();
		return address.isEmpty()
			? option.name
			: u"%1 · %2"_q.arg(option.name, address);
	}
	return u"Saved proxy"_q;
}

[[nodiscard]] QString CoreProxyLink(QString text) {
	text = text.trimmed();
	auto url = QUrl(text, QUrl::StrictMode);
	for (const auto &option : kCoreProxyOptions) {
		if (option.scheme != url.scheme()) {
			continue;
		}
		if (option.type == CoreProxyType::Shadowsocks) {
			// Core also understands legacy links that Qt cannot parse.
			return text.startsWith(u"ss://"_q)
				&& !text.contains(u'\n')
				&& !text.contains(u'\r')
				? text
				: QString();
		}
		if (!url.isValid()
			|| url.host().isEmpty()
			|| url.port() == 0
			|| url.hasQuery()
			|| url.hasFragment()
			|| (!url.path().isEmpty() && url.path() != u"/"_q)) {
			return {};
		}
		url.setPath(QString());
		url.setPort(url.port(option.defaultPort));
		return url.toString(QUrl::FullyEncoded);
	}
	return {};
}

struct MailSecurityOption {
	QString label;
	QString value;
};

const auto kMailSecurityOptions = std::array{
	MailSecurityOption{ u"Automatic"_q, QString() },
	MailSecurityOption{ u"SSL/TLS"_q, u"ssl"_q },
	MailSecurityOption{ u"STARTTLS"_q, u"starttls"_q },
	MailSecurityOption{ u"Off"_q, u"plain"_q },
};

[[nodiscard]] QString RpcError(const QJsonObject &reply) {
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
	return u"Request failed."_q;
}

[[nodiscard]] bool HasError(const QJsonObject &reply) {
	return reply.contains(u"error"_q);
}

[[nodiscard]] QString MadmailSetupError(const QString &error) {
	const auto prefix = u"Cannot create account, unexpected server response:\n"_q;
	if (const auto offset = error.indexOf(prefix); offset >= 0) {
		const auto quoted = error.sliced(offset + prefix.size()).trimmed();
		const auto wrapper = QJsonDocument::fromJson(
			(u"["_q + quoted + u"]"_q).toUtf8()).array();
		if (wrapper.size() == 1 && wrapper.at(0).isString()) {
			const auto response = QJsonDocument::fromJson(
				wrapper.at(0).toString().toUtf8()).object();
			const auto message = response.value(u"error"_q).toString().simplified();
			if (!message.isEmpty()) {
				return message.left(240);
			}
		}
		return u"The Madmail server returned an unexpected response."_q;
	}
	if (error.contains(u"Cannot create account, response is malformed:"_q)) {
		return u"The Madmail server returned an invalid registration response."_q;
	}
	return error.simplified().left(240);
}

[[nodiscard]] QImage LoadCoverImage() {
	auto embedded = QImage(u":/gui/art/logo_256_no_margin.png"_q);
	if (!embedded.isNull()) {
		return embedded;
	}
	const auto dir = QCoreApplication::applicationDirPath();
	const QStringList candidates = {
		dir + u"/intro1.png"_q,
		dir + u"/../intro1.png"_q,
		QDir::currentPath() + u"/intro1.png"_q,
	};
	for (const auto &path : candidates) {
		if (QFileInfo::exists(path)) {
			auto image = QImage(path);
			if (!image.isNull()) {
				return image;
			}
		}
	}
	return {};
}

using Delta::AskChoice;
using Delta::AskText;

[[nodiscard]] QStringList CandidateDeltaChatDesktopAccountDirs() {
	QStringList result;
	const auto addUnique = [&](const QString &path) {
		if (!path.isEmpty() && !result.contains(path)) {
			result.push_back(path);
		}
	};
	const auto configRoot = QStandardPaths::writableLocation(
		QStandardPaths::GenericConfigLocation);
	if (!configRoot.isEmpty()) {
		addUnique(configRoot + u"/DeltaChat/accounts"_q);
	}
	const auto home = QDir::homePath();
	addUnique(home + u"/.config/DeltaChat/accounts"_q);
	addUnique(home + u"/.var/app/chat.delta.desktop/config/DeltaChat/accounts"_q);
	addUnique(home + u"/snap/deltachat-desktop/current/.config/DeltaChat/accounts"_q);
	return result;
}

[[nodiscard]] QString NormalizeDeltaChatAccountsDir(const QString &picked) {
	if (picked.isEmpty()) {
		return QString();
	}
	if (QFileInfo::exists(picked + u"/accounts.toml"_q)) {
		return picked;
	}
	if (QFileInfo::exists(picked + u"/accounts/accounts.toml"_q)) {
		return picked + u"/accounts"_q;
	}
	// Also allow an accounts dir that directly holds <id>/dc.db subdirs.
	QDir dir(picked);
	for (const auto &sub : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
		if (QFileInfo::exists(sub.absoluteFilePath() + u"/dc.db"_q)) {
			return picked;
		}
	}
	if (QDir(picked + u"/accounts"_q).exists()) {
		QDir sub(picked + u"/accounts"_q);
		for (const auto &entry : sub.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
			if (QFileInfo::exists(entry.absoluteFilePath() + u"/dc.db"_q)) {
				return picked + u"/accounts"_q;
			}
		}
	}
	return QString();
}

[[nodiscard]] QStringList FindSourceAccountDbs(const QString &accountsDir) {
	QStringList dbs;
	QDir dir(accountsDir);
	for (const auto &entry : dir.entryInfoList(
			QDir::Dirs | QDir::NoDotAndDotDot,
			QDir::Name)) {
		const auto db = entry.absoluteFilePath() + u"/dc.db"_q;
		if (QFileInfo::exists(db)) {
			dbs.push_back(db);
		}
	}
	return dbs;
}

[[nodiscard]] bool CopyDirectoryRecursive(const QString &src, const QString &dst) {
	QDir srcDir(src);
	if (!srcDir.exists()) {
		return true;
	}
	if (!QDir().mkpath(dst)) {
		return false;
	}
	for (const auto &entry : srcDir.entryInfoList(
			QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
		const auto target = dst + '/' + entry.fileName();
		if (entry.isDir()) {
			if (!CopyDirectoryRecursive(entry.absoluteFilePath(), target)) {
				return false;
			}
		} else {
			if (QFileInfo::exists(target)) {
				QFile::remove(target);
			}
			if (!QFile::copy(entry.absoluteFilePath(), target)) {
				return false;
			}
		}
	}
	return true;
}

} // namespace

DeltaOnboarding::DeltaOnboarding(
	QWidget *parent,
	not_null<Window::Controller*> controller,
	not_null<Main::Account*> account,
	std::shared_ptr<DeltaRpc> existing)
: RpWidget(parent)
, _controller(controller)
, _account(account)
, _keep(std::move(existing))
, _cover(LoadCoverImage()) {
	if (_keep) {
		_rpc = _keep.get();
		_live = true;
		_anyConfigured = true;
		_startup.markLiveAdd();
	}
	_setupTable = Delta::ProfileSetupTableFor(_rpc);
	createControls();
	QCoreApplication::instance()->installEventFilter(this);
	applyPage();
	updateSetupLock();
	if (!_live) {
		startBackend();
	}
}

void DeltaOnboarding::setFinishedCallback(Fn<void()> callback) {
	_finished = std::move(callback);
	if (_back) {
		applyPage();
	}
}

void DeltaOnboarding::closeLive() {
	if (_creatingProfile) {
		return;
	}
	const auto done = _finished;
	if (done) {
		crl::on_main(this, done);
	}
}

DeltaOnboarding::~DeltaOnboarding() = default;

void DeltaOnboarding::createControls() {
	_next.create(this, rpl::single(QString()), st::introNextButton);
	_next->setClickedCallback([=] { activatePrimary(); });

	_alternative.create(this, u"I Already Have a Profile"_q, st::introLink);
	_alternative->setClickedCallback([=] { showAlternative(); });

	_relayNotice.create(
		this,
		u"Default setup creates an account on an official Chatmail relay."_q,
		st::introDescription);
	_madmailServer.create(this, st::introDescription);
	_madmailServer->setBreakEverywhere(true);
	_dismissMadmail.create(this, st::boxTitleClose);
	_dismissMadmail->setAccessibleName(u"Remove Madmail server"_q);
	_dismissMadmail->setFocusPolicy(Qt::StrongFocus);
	_dismissMadmail->setPointerCursor(true);
	_dismissMadmail->setClickedCallback([=] { dismissMadmail(); });
	_privacy.create(this, u"Privacy Policy"_q, st::introLink);
	_privacy->setClickedCallback([=] {
		File::OpenUrl(kPrivacyUrl);
	});

	_otherServer.create(this, u"Use Other Server"_q, st::introLink);
	_otherServer->setClickedCallback([=] { showOtherServer(); });

	_back.create(this, st::introBackButton);
	_back->setClickedCallback([=] { goBack(); });

	_menuButton.create(this, rpl::single(u"Menu"_q), st::defaultBoxButton);
	_menuButton->setTextTransform(Ui::RoundButtonTextTransform::ToUpper);
	_menuButton->setClickedCallback([=] { showMenu(); });

	_proxyButton.create(this, st::introBackButton);
	_proxyButton->setFocusPolicy(Qt::StrongFocus);
	_proxyButton->setPointerCursor(true);
	_proxyButton->setClickedCallback([=] { askProxy(); });
	setProxyButtonState(false);

	_photo.create(
		this,
		_controller,
		Ui::UserpicButton::Role::ChoosePhoto,
		st::defaultUserpicButton);
	_photo->showCustomOnChosen();
	_photo->chosenImages(
	) | rpl::on_next([=](Ui::UserpicButton::ChosenImage &&chosen) {
		_avatar = std::move(chosen.image);
	}, _photo->lifetime());

	_name.create(
		this,
		st::introName,
		rpl::single(u"Your Name"_q));
	_name->submits() | rpl::on_next([=] {
		createProfile();
	}, _name->lifetime());

	_status.create(this, QString(), st::introErrorCentered);
	_status->hide();
}

QString AccountsPathFile() {
	return Delta::CoreAccountsPathFile();
}

QString ResolveAccountsPath() {
	return Delta::ResolveCoreAccountsPath();
}

void DeltaOnboarding::chooseDataFolder() {
	FileDialog::GetFolder(
		this,
		u"Data Folder"_q,
		ResolveAccountsPath(),
		crl::guard(this, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			QDir().mkpath(QFileInfo(AccountsPathFile()).absolutePath());
			auto file = QFile(AccountsPathFile());
			if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				file.write(path.toUtf8());
			}
			Ui::show(Ui::MakeInformBox(
				u"Profiles will be stored in:\n%1\n\nRestart the app to use this folder."_q.arg(path)));
		}));
}

void DeltaOnboarding::startBackend() {
	if (_account->backend() != Main::AccountBackend::Core) {
		_startup.failDiscovery(
			tr::lng_delta_account_core_required(tr::now));
		syncStartupUi(_startup.error);
		return;
	}
	auto program = Delta::CoreManager::Instance().resolveRpcBinary();
	const auto accounts = ResolveAccountsPath();
	QDir().mkpath(accounts);
	_rpc = new DeltaRpc(this);
	_setupTable = Delta::ProfileSetupTableFor(_rpc);
	_rpc->start(program, accounts);
	bootstrap();
	pumpEvents();
}

void DeltaOnboarding::setInnerFocus() {
	if (_page == Page::Profile) {
		_name->setFocusFast();
	} else {
		setFocus(Qt::OtherFocusReason);
	}
}

void DeltaOnboarding::applyPage() {
	const auto welcome = (_page == Page::Welcome);
	const auto showMadmail = !welcome && !_madmailEndpoint.isEmpty();
	const auto chooseServer = !welcome && !_pendingMadmailAccountId;
	updateTexts();
	_next->setVisible(true);
	_alternative->setVisible(welcome && !_pendingMadmailAccountId);
	_relayNotice->setVisible(chooseServer && !showMadmail);
	_privacy->setVisible(chooseServer && !showMadmail);
	_madmailServer->setVisible(showMadmail);
	_dismissMadmail->setVisible(showMadmail);
	_otherServer->setVisible(chooseServer && !showMadmail);
	_back->setVisible(!welcome || _anyConfigured || bool(_finished));
	_back->setIconColorOverride(welcome
		? std::make_optional(QColor(255, 255, 255))
		: std::nullopt);
	_back->setRippleColorOverride(welcome
		? &st::activeButtonBgRipple
		: nullptr);
	_back->raise();
	_menuButton->setVisible(!welcome);
	_proxyButton->setVisible(!welcome);
	_photo->setVisible(!welcome);
	_name->setVisible(!welcome);
	updateControlsGeometry();
	update();
}

void DeltaOnboarding::updateTexts() {
	const auto welcome = (_page == Page::Welcome);
	QString title;
	QString description;
	if (welcome) {
		title = _anyConfigured
			? u"Add Profile"_q
			: u"Welcome to Deltagram"_q;
		description = u"Secure Decentralized Chat"_q;
	} else {
		title = _teamProfile
			? u"Create Team Profile"_q
			: u"Create new profile"_q;
		if (_teamProfile) {
			description = u"A \"Team Profile\" is managed collectively by a group of people or an organization. Team Profiles are experimental and subject to change."_q;
		}
		_name->setPlaceholder(rpl::single(_teamProfile
			? u"Team Name"_q
			: u"Your Name"_q));
	}
	_next->setText(rpl::single(_pendingMadmailAccountId
		? (welcome ? u"Continue Profile Setup"_q : u"Continue"_q)
		: (!welcome && !_madmailEndpoint.isEmpty())
		? u"Retry Madmail"_q
		: _startup.nextLabel(welcome)));
	_title.create(
		this,
		title,
		welcome ? st::introCoverTitle : st::introTitle);
	_description.create(
		this,
		description,
		welcome ? st::introCoverDescription : st::introDescription);
	_title->show();
	_description->setVisible(!description.isEmpty());
	_status->raise();
	_next->raise();
}

int DeltaOnboarding::contentLeft() const {
	return (width() - st::introNextButton.width) / 2;
}

int DeltaOnboarding::contentTop() const {
	auto result = std::max(
		(height() - st::introHeight) / 2,
		int(st::introStepTopMin));
	if (_page == Page::Welcome) {
		const auto full = result + st::introNextTop + st::introContentTopAdd;
		const auto added = 1. - std::clamp(
			float64(full - st::windowMinHeight)
				/ (st::introStepHeightFull - st::windowMinHeight),
			0.,
			1.);
		result += int(base::SafeRound(added * st::introContentTopAdd));
	}
	return result;
}

void DeltaOnboarding::updateControlsGeometry() {
	if (!_title || !_description || !_next) {
		return;
	}
	const auto top = contentTop();
	const auto welcome = (_page == Page::Welcome);
	auto statusTop = top + st::introErrorTop;
	_status->resizeToWidth(width());
	_next->moveToLeft((width() - _next->width()) / 2, top + st::introNextTop);
	if (welcome) {
		_title->moveToLeft(
			(width() - _title->width()) / 2,
			top + st::introCoverTitleTop);
		_description->moveToLeft(
			(width() - _description->width()) / 2,
			top + st::introCoverDescriptionTop);
		_alternative->moveToLeft(
			(width() - _alternative->width()) / 2,
			_next->y() + _next->height() + _alternative->height());
		if (_anyConfigured || _finished) {
			_back->moveToLeft(0, 0);
		}
	} else {
		_title->moveToLeft(
			_back->width(),
			(_back->height() - _title->height()) / 2);
		_photo->moveToLeft(
			(width() - _photo->width()) / 2,
			top + st::introLinkTop);
		const auto photoBottom = _photo->y() + _photo->height();
		auto nameTop = photoBottom + 2 * st::introSettingsSkip;
		if (_teamProfile) {
			_description->resizeToWidth(_next->width());
			_description->moveToLeft(
				contentLeft(),
				photoBottom + st::introSettingsSkip);
			nameTop = _description->y()
				+ _description->height()
				+ st::introSettingsSkip;
		}
		_name->moveToLeft(contentLeft(), nameTop);
		auto formBottom = _name->y() + _name->height();
		if (!_madmailEndpoint.isEmpty()) {
			const auto available = _next->width() - _dismissMadmail->width();
			_madmailServer->resizeToWidth(available);
			const auto rowTop = formBottom + 4;
			const auto rowHeight = std::max(
				_madmailServer->height(),
				_dismissMadmail->height());
			_madmailServer->moveToLeft(
				contentLeft(),
				rowTop + (rowHeight - _madmailServer->height()) / 2);
			_dismissMadmail->moveToLeft(
				contentLeft() + available,
				rowTop + (rowHeight - _dismissMadmail->height()) / 2);
			formBottom = rowTop + rowHeight;
		} else {
			_relayNotice->resizeToWidth(_next->width());
			_relayNotice->moveToLeft(contentLeft(), formBottom + 12);
			_privacy->moveToLeft(
				contentLeft(),
				_relayNotice->y() + _relayNotice->height() + 4);
			formBottom = _privacy->y() + _privacy->height();
		}
		statusTop = std::max(
			statusTop,
			formBottom + st::introPhoneTop);
		const auto statusSpace = _status->isHidden()
			? 0
			: _status->height() + st::introPhoneTop;
		_next->moveToLeft(
			(width() - _next->width()) / 2,
			std::max(
				top + st::introNextTop,
				statusTop + std::max(
					st::introNextTop - st::introErrorTop,
					statusSpace)));
		_otherServer->moveToLeft(
			(width() - _otherServer->width()) / 2,
			_next->y() + _next->height() + _otherServer->height());
		_back->moveToLeft(0, 0);
		_menuButton->moveToRight(
			st::introSettingsSkip + _proxyButton->width(),
			st::introSettingsSkip);
		_proxyButton->moveToRight(
			st::introSettingsSkip,
			0);
	}
	_status->moveToLeft(0, statusTop);
}

void DeltaOnboarding::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), st::windowBg);
	if (_pageTransition.animating()
		&& !_transitionFrom.isNull()
		&& !_transitionTo.isNull()) {
		const auto progress = _pageTransition.value(1.);
		const auto dir = _transitionForward ? 1 : -1;
		const auto slide = std::min(width() / 3, 180);
		const auto fromX = -dir * int(std::round(slide * progress));
		const auto toX = dir * int(std::round(slide * (1. - progress)));
		p.setOpacity(std::clamp(1. - progress * 1.25, 0., 1.));
		p.drawPixmap(QPoint(fromX, 0), _transitionFrom);
		p.setOpacity(std::clamp(progress, 0., 1.));
		p.drawPixmap(QPoint(toX, 0), _transitionTo);
		return;
	}
	if (_page == Page::Welcome) {
		paintCover(p);
	}
}

void DeltaOnboarding::paintCover(QPainter &p) {
	const auto coverHeight = st::introCoverHeight;
	auto gradient = QLinearGradient(0, 0, 0, coverHeight);
	gradient.setColorAt(0., st::introCoverTopBg->c);
	gradient.setColorAt(1., st::introCoverBottomBg->c);
	p.fillRect(0, 0, width(), coverHeight, gradient);

	auto left = 0;
	auto right = 0;
	if (width() < st::introCoverMaxWidth) {
		const auto iconsMaxSkip = st::introCoverMaxWidth
			- st::introCoverLeft.width()
			- st::introCoverRight.width();
		const auto iconsSkip = st::introCoverIconsMinSkip
			+ (iconsMaxSkip - st::introCoverIconsMinSkip)
				* (width() - st::introStepWidth)
				/ (st::introCoverMaxWidth - st::introStepWidth);
		const auto outside = iconsSkip
			+ st::introCoverLeft.width()
			+ st::introCoverRight.width()
			- width();
		left = -outside / 2;
		right = -outside - left;
	}
	st::introCoverLeft.paint(
		p,
		left,
		coverHeight - st::introCoverLeft.height(),
		width());
	st::introCoverRight.paint(
		p,
		width() - right - st::introCoverRight.width(),
		coverHeight - st::introCoverRight.height(),
		width());

	if (!_cover.isNull()) {
		const auto target = _cover.scaled(
			QSize(width(), coverHeight - 48) * style::DevicePixelRatio(),
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		const auto size = target.size() / style::DevicePixelRatio();
		p.drawImage(
			QRect(
				QPoint((width() - size.width()) / 2, 24),
				size),
			target);
	} else {
		st::introCoverIcon.paint(
			p,
			(width() - st::introCoverIcon.width()) / 2
				- st::introCoverIconLeft,
			st::introCoverIconTop,
			width());
	}
}

void DeltaOnboarding::resizeEvent(QResizeEvent *e) {
	finishProfileFade();
	if (_pageTransition.animating()) {
		finishPageTransition();
	}
	updateControlsGeometry();
}

void DeltaOnboarding::openShell(int accountId) {
	if (_handedOver || !_rpc || accountId == 0) {
		return;
	}
	if (_startup.knownAccountId != 0 && accountId != _startup.knownAccountId) {
		return;
	}
	const auto failOpen = [=](const QString &error) {
		_handedOver = false;
		_startup.failOpen(error);
		syncStartupUi(error);
	};
	if (_live) {
		_handedOver = true;
		updateSetupLock();
		Delta::SwitchProfile(accountId, crl::guard(this, [=](QString error) {
			if (!error.isEmpty()) {
				failOpen(error);
				return;
			}
			Delta::ProfileSetupNoteOpened(_setupTable, accountId);
			closeLive();
		}));
		return;
	}
	const auto otherOwns = Delta::Active()
		&& (!_account->sessionExists()
			|| !Delta::OwnsSession(&_account->session()));
	const auto startCheck = Main::EvaluateCoreSessionStart({
		_account->backend(),
		_account->sessionExists(),
		otherOwns,
	});
	if (startCheck != Main::CoreSessionStartResult::Allowed) {
		failOpen(Delta::CoreSessionStartErrorText(startCheck));
		return;
	}
	_handedOver = true;
	updateSetupLock();
	const auto openProfile = [=] {
		call(u"get_config"_q, { accountId, u"displayname"_q }, [=](QJsonObject config) {
			if (HasError(config)) {
				failOpen(RpcError(config));
				return;
			}
			const auto otherOwns = Delta::Active()
				&& (!_account->sessionExists()
					|| !Delta::OwnsSession(&_account->session()));
			const auto startCheck = Main::EvaluateCoreSessionStart({
				_account->backend(),
				_account->sessionExists(),
				otherOwns,
			});
			if (startCheck != Main::CoreSessionStartResult::Allowed) {
				failOpen(Delta::CoreSessionStartErrorText(startCheck));
				return;
			}
			Delta::ProfileSetupNoteOpened(_setupTable, accountId);
			const auto name = config.value(u"result"_q).toString();
			const auto rpc = std::shared_ptr<DeltaRpc>(_rpc);
			_rpc = nullptr;
			rpc->setParent(nullptr);
			Delta::StartSession(
				_account,
				rpc,
				accountId,
				name.isEmpty() ? u"Me"_q : name);
		});
	};
	// WHY: Open retry must select the same known id before handing over the session.
	if (_startup.knownAccountId == accountId) {
		call(u"select_account"_q, { accountId }, [=](QJsonObject reply) {
			if (HasError(reply)) {
				failOpen(RpcError(reply));
				return;
			}
			openProfile();
		});
		return;
	}
	openProfile();
}

bool DeltaOnboarding::eventFilter(QObject *object, QEvent *e) {
	if (e->type() == QEvent::MouseButtonPress
		&& static_cast<QMouseEvent*>(e)->button() == Qt::BackButton
		&& isVisible()
		&& object->isWidgetType()) {
		const auto widget = static_cast<QWidget*>(object);
		if (widget == this || isAncestorOf(widget)) {
			goBack();
			return true;
		}
	}
	return Ui::RpWidget::eventFilter(object, e);
}

void DeltaOnboarding::keyPressEvent(QKeyEvent *e) {
	if (setupBusy()) {
		e->accept();
		return;
	}
	if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_Back) {
		goBack();
	} else if (e->key() == Qt::Key_Enter
		|| e->key() == Qt::Key_Return
		|| e->key() == Qt::Key_Space) {
		activatePrimary();
	}
}

void DeltaOnboarding::setStatus(const QString &text) {
	_status->setText(text);
	_status->setVisible(!text.isEmpty());
	updateControlsGeometry();
}

void DeltaOnboarding::call(
		const QString &method,
		const QJsonArray &params,
		DeltaRpc::Callback done) {
	if (!_rpc) {
		const auto error = u"Chatmail core is not running."_q;
		setStatus(error);
		if (done) done(QJsonObject{{ u"error"_q, error }});
		return;
	}
	_rpc->call(method, params, crl::guard(this, [done = std::move(done)](QJsonObject reply) {
		if (done) done(std::move(reply));
	}));
}

void DeltaOnboarding::setTransitionChildrenHidden(bool hidden) {
	const auto setVis = [&](QWidget *w) {
		if (w) {
			w->setVisible(!hidden);
		}
	};
	if (hidden) {
		setVis(_title.data());
		setVis(_description.data());
		setVis(_status.data());
		setVis(_next.data());
		setVis(_alternative.data());
		setVis(_relayNotice.data());
		setVis(_madmailServer.data());
		setVis(_dismissMadmail.data());
		setVis(_privacy.data());
		setVis(_otherServer.data());
		setVis(_back.data());
		setVis(_menuButton.data());
		setVis(_proxyButton.data());
		setVis(_photo.data());
		setVis(_name.data());
	} else {
		applyPage();
	}
}

void DeltaOnboarding::finishPageTransition() {
	if (!_pageTransition.animating()
		&& _transitionFrom.isNull()
		&& _transitionTo.isNull()) {
		return;
	}
	_pageTransition.stop();
	_transitionFrom = QPixmap();
	_transitionTo = QPixmap();
	setTransitionChildrenHidden(false);
	if (_page == Page::Profile && _name) {
		_name->setFocusFast();
	}
	update();
}

void DeltaOnboarding::animateInFrom(QPixmap fromCache) {
	if (anim::Disabled() || fromCache.isNull() || size().isEmpty()) {
		return;
	}
	finishPageTransition();
	_transitionFrom = std::move(fromCache);
	_transitionTo = Ui::GrabWidget(this);
	_transitionForward = true;
	setTransitionChildrenHidden(true);
	_pageTransition.start(
		[=] {
			if (!_pageTransition.animating()) {
				finishPageTransition();
			} else {
				update();
			}
		},
		0.,
		1.,
		260,
		anim::easeOutCubic);
	update();
}

void DeltaOnboarding::startPageTransition(Page target, bool forward) {
	finishProfileFade();
	if (_page == target) {
		applyPage();
		return;
	}
	if (anim::Disabled() || isHidden() || size().isEmpty()) {
		_page = target;
		applyPage();
		if (_page == Page::Profile && _name) {
			_name->setFocusFast();
		}
		return;
	}
	finishPageTransition();
	_transitionFrom = Ui::GrabWidget(this);
	_page = target;
	applyPage();
	_transitionTo = Ui::GrabWidget(this);
	_transitionForward = forward;
	setTransitionChildrenHidden(true);
	_pageTransition.start(
		[=] {
			if (!_pageTransition.animating()) {
				finishPageTransition();
			} else {
				update();
			}
		},
		0.,
		1.,
		260,
		anim::easeOutCubic);
	update();
}

void DeltaOnboarding::fadeProfileChange(Fn<void()> change) {
	if (anim::Disabled() || _page != Page::Profile || !isVisible() || size().isEmpty()) {
		finishProfileFade();
		change();
		return;
	}
	finishPageTransition();
	const auto top = _name->y() + _name->height();
	const auto area = rect().adjusted(0, top, 0, 0);
	if (area.isEmpty()) {
		finishProfileFade();
		change();
		return;
	}
	const auto previous = Ui::GrabWidget(this, area);
	finishProfileFade();
	change();

	const auto overlay = _profileFadeOverlay.emplace(this);
	overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
	overlay->setGeometry(area);
	overlay->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(overlay);
		const auto progress = _profileFade.value(1.);
		// Fade through the form background so the two layouts do not overlap.
		p.setOpacity(std::min(1., 2. * (1. - progress)));
		p.fillRect(overlay->rect(), st::windowBg);
		if (progress < .5) {
			p.setOpacity(1. - 2. * progress);
			p.drawPixmap(0, 0, previous);
		}
	}, overlay->lifetime());
	overlay->raise();
	overlay->show();
	_profileFade.start([=] {
		if (_profileFade.animating()) {
			overlay->update();
		} else {
			finishProfileFade();
		}
	}, 0., 1., 220, anim::linear);
}

void DeltaOnboarding::finishProfileFade() {
	_profileFade.stop();
	_profileFadeOverlay.reset();
}

void DeltaOnboarding::goBack() {
	if (setupBusy()) {
		return;
	}
	if (_page == Page::Welcome) {
		closeLive();
	} else {
		showWelcome();
	}
}

void DeltaOnboarding::showWelcome() {
	if (setupBusy()) {
		return;
	}
	if (!_pendingMadmailAccountId) {
		_teamProfile = false;
	}
	setStatus(QString());
	startPageTransition(Page::Welcome, false);
}

void DeltaOnboarding::showProfile() {
	if (_startup.primaryAction() == Delta::StartupState::Action::OpenKnown) {
		openShell(_startup.knownAccountId);
		return;
	}
	if (setupBusy() || !_startup.canCreate()) {
		return;
	}
	setStatus(QString());
	startPageTransition(Page::Profile, true);
	ensureFreshAccount([=](QJsonObject reply) {
		updateSetupLock();
		if (HasError(reply)) {
			setStatus(RpcError(reply));
		} else {
			refreshProxyButton();
		}
	});
}

void DeltaOnboarding::activatePrimary() {
	if (setupBusy()) {
		return;
	}
	if (_pendingMadmailAccountId) {
		if (_page == Page::Welcome) {
			startPageTransition(Page::Profile, true);
			setStatus(u"Madmail account ready. Enter your name to continue."_q);
		} else {
			createProfile();
		}
		return;
	}
	switch (_startup.primaryAction()) {
	case Delta::StartupState::Action::None:
		return;
	case Delta::StartupState::Action::RetryDiscovery:
		bootstrap();
		return;
	case Delta::StartupState::Action::OpenKnown:
		openShell(_startup.knownAccountId);
		return;
	case Delta::StartupState::Action::Create:
		if (_page == Page::Welcome) {
			showProfile();
		} else {
			createProfile();
		}
		return;
	}
}

void DeltaOnboarding::syncStartupUi(const QString &status) {
	setStatus(status);
	updateTexts();
	updateSetupLock();
	updateControlsGeometry();
}

void DeltaOnboarding::showMenu() {
	if (setupBusy() || !_startup.canCreate()) {
		return;
	}
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::defaultPopupMenu);
	_menu->addAction(u"Data Folder"_q, [=] { chooseDataFolder(); });
	_menu->addAction(
		_teamProfile
			? u"Create Personal Profile"_q
			: u"Create Team Profile"_q,
		[=] { toggleTeamProfile(); });
	_menu->popup(_menuButton->mapToGlobal(
		QPoint(0, _menuButton->height())));
}

void DeltaOnboarding::toggleTeamProfile() {
	if (_teamProfile) {
		_teamProfile = false;
		updateTexts();
		updateControlsGeometry();
		return;
	}
	const auto confirmed = Fn<void(Fn<void()>)>(crl::guard(this, [=](
			Fn<void()> close) {
		_teamProfile = true;
		updateTexts();
		updateControlsGeometry();
		close();
	}));
	Ui::show(Ui::MakeConfirmBox({
		.text = u"A \"Team Profile\" is managed collectively by a group of people or an organization.\n\nTeam Profiles are experimental and subject to change."_q,
		.confirmed = confirmed,
		.confirmText = u"Continue"_q,
	}));
}

void DeltaOnboarding::askProxy() {
	if (_accountId == 0 || setupBusy()) {
		return;
	}
	const auto account = _accountId;
	lockSetup();
	call(
		u"batch_get_config"_q,
		{ account, QJsonArray{ u"proxy_url"_q, u"proxy_enabled"_q } },
		[=](QJsonObject reply) {
			unlockSetup();
			if (account != _accountId) {
				return;
			}
			if (HasError(reply)) {
				setStatus(RpcError(reply));
				return;
			}
			const auto config = reply.value(u"result"_q).toObject();
			const auto proxies = config.value(u"proxy_url"_q).toString().split(
				u'\n',
				Qt::SkipEmptyParts);
			const auto enabled = config.value(u"proxy_enabled"_q).toString() == u"1"_q;
			setProxyButtonState(enabled);
			Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_proxy_settings());
				box->setWidth(st::boxWideWidth);
				const auto selected = std::make_shared<Ui::RadiobuttonGroup>(
					enabled && !proxies.isEmpty() ? 0 : -1);
				const auto addOption = [=](int index, const QString &label) {
					box->addRow(object_ptr<Ui::Radiobutton>(
						box,
						selected,
						index,
						label),
						st::proxyUsePadding);
				};
				addOption(-1, tr::lng_proxy_disable(tr::now));
				for (auto i = 0; i != proxies.size(); ++i) {
					addOption(i, CoreProxyLabel(proxies[i]));
				}
				const auto apply = crl::guard(this, [=](QString url) {
					if (account == _accountId) {
						saveProxy(std::move(url));
					}
				});
				box->addButton(tr::lng_settings_save(), [=] {
					const auto index = selected->current();
					box->closeBox();
					apply(index < 0 ? QString() : proxies[index]);
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
				const auto add = crl::guard(this, [=] { addProxy(account); });
				box->addLeftButton(tr::lng_proxy_add(), [=] {
					box->closeBox();
					add();
				});
			}));
		});
}

void DeltaOnboarding::setProxyButtonState(bool enabled) {
	const auto icon = enabled ? &st::connectingProxyOn : &st::connectingProxyOff;
	_proxyButton->setIconOverride(icon, icon);
	const auto label = enabled ? u"Proxy enabled"_q : tr::lng_proxy_settings(tr::now);
	_proxyButton->setAccessibleName(label);
	_proxyButton->setToolTip(label);
}

void DeltaOnboarding::addProxy(int account) {
	if (setupBusy() || account != _accountId) {
		return;
	}
	const auto apply = crl::guard(this, [=](QString url, Fn<void(bool)> done) {
		if (account == _accountId) {
			saveProxy(std::move(url), std::move(done));
		} else {
			done(false);
		}
	});
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_proxy_add());
		box->setWidth(st::boxWideWidth);
		const auto type = std::make_shared<Ui::RadioenumGroup<CoreProxyType>>(
			CoreProxyType::Socks5);
		for (const auto &option : kCoreProxyOptions) {
			box->addRow(object_ptr<Ui::Radioenum<CoreProxyType>>(
				box,
				type,
				option.type,
				option.name),
				st::proxyEditTypePadding);
		}
		const auto socket = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				box,
				object_ptr<Ui::VerticalLayout>(box)),
			style::margins());
		const auto fields = socket->entity();
		fields->add(object_ptr<Ui::FlatLabel>(
			fields,
			tr::lng_proxy_address_label(),
			st::proxyEditTitle),
			st::proxyEditTitlePadding);
		const auto address = fields->add(object_ptr<Ui::FixedHeightWidget>(
			fields,
			st::connectionHostInputField.heightMin),
			st::proxyEditInputPadding);
		const auto host = Ui::CreateChild<Ui::InputField>(
			address,
			st::connectionHostInputField,
			tr::lng_connection_host_ph());
		const auto port = Ui::CreateChild<Ui::NumberInput>(
			address,
			st::connectionPortInputField,
			tr::lng_connection_port_ph(),
			QString(),
			65535);
		address->widthValue() | rpl::on_next([=](int width) {
			host->resize(width - port->width() - st::proxyEditSkip, host->height());
			host->moveToLeft(0, 0);
			port->moveToRight(0, 0);
		}, address->lifetime());
		fields->add(object_ptr<Ui::FlatLabel>(
			fields,
			tr::lng_proxy_credentials_optional(),
			st::proxyEditTitle),
			st::proxyEditTitlePadding);
		const auto user = fields->add(object_ptr<Ui::InputField>(
			fields,
			st::connectionUserInputField,
			tr::lng_connection_user_ph()),
			st::proxyEditInputPadding);
		user->setInputMethodHints(Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
		const auto passwordRow = fields->add(object_ptr<Ui::FixedHeightWidget>(
			fields,
			st::connectionPasswordInputField.heightMin),
			st::proxyEditInputPadding);
		const auto password = Ui::CreateChild<Ui::PasswordInput>(
			passwordRow,
			st::connectionPasswordInputField,
			tr::lng_connection_password_ph());
		passwordRow->widthValue() | rpl::on_next([=](int width) {
			password->resize(width, password->height());
		}, passwordRow->lifetime());
		const auto shadow = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::FixedHeightWidget>>(
				box,
				object_ptr<Ui::FixedHeightWidget>(
					box,
					st::connectionPasswordInputField.heightMin)));
		const auto link = Ui::CreateChild<Ui::PasswordInput>(
			shadow->entity(),
			st::connectionPasswordInputField,
			rpl::single(u"Shadowsocks link (ss://…)"_q));
		shadow->entity()->widthValue() | rpl::on_next([=](int width) {
			link->resize(width, link->height());
		}, link->lifetime());
		type->value() | rpl::on_next([=](CoreProxyType value) {
			const auto shadowsocks = value == CoreProxyType::Shadowsocks;
			socket->toggle(!shadowsocks, anim::type::instant);
			shadow->toggle(shadowsocks, anim::type::instant);
		}, box->lifetime());
		const auto error = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			st::boxDividerLabel),
			st::proxyAboutSponsorPadding);
		error->setTextColorOverride(st::boxTextFgError->c);
		const auto saving = std::make_shared<bool>(false);
		const auto submit = [=](QString text) {
			if (*saving) {
				return;
			}
			auto url = CoreProxyLink(std::move(text));
			if (url.isEmpty()) {
				error->setText(u"Enter a valid address for one of the proxy types above."_q);
				return;
			}
			*saving = true;
			error->setText(QString());
			apply(std::move(url), crl::guard(box, [=](bool saved) {
				*saving = false;
				if (saved) {
					box->closeBox();
				} else {
					error->setText(u"Could not save this proxy. Check the address and credentials."_q);
				}
			}));
		};
		const auto save = [=] {
			const auto &option = kCoreProxyOptions[int(type->current())];
			if (option.type == CoreProxyType::Shadowsocks) {
				submit(link->getLastText().trimmed().startsWith(u"ss://"_q)
					? link->getLastText()
					: QString());
				return;
			}
			auto url = QUrl();
			url.setScheme(option.scheme);
			url.setHost(host->getLastText().trimmed());
			const auto enteredPort = port->getLastText();
			url.setPort(enteredPort.isEmpty()
				? option.defaultPort
				: enteredPort.toInt());
			const auto username = user->getLastText();
			const auto secret = password->getLastText();
			if (!username.isEmpty() || !secret.isEmpty()) {
				url.setUserName(username);
				url.setPassword(secret.isEmpty() ? u""_q : secret);
			}
			submit(url.toString(QUrl::FullyEncoded));
		};
		host->submits() | rpl::on_next([=] { port->setFocus(); }, host->lifetime());
		QObject::connect(port, &Ui::NumberInput::submitted, user, [=] {
			user->setFocusFast();
		});
		user->submits() | rpl::on_next([=] { password->setFocus(); }, user->lifetime());
		QObject::connect(password, &Ui::PasswordInput::submitted, box.get(), save);
		QObject::connect(link, &Ui::PasswordInput::submitted, box.get(), save);
		box->setFocusCallback([=] { host->setFocusFast(); });
		box->addButton(tr::lng_settings_save(), save);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		box->addLeftButton(tr::lng_proxy_add_from_clipboard(), [=] {
			submit(QGuiApplication::clipboard()->text());
		});
	}));
}

void DeltaOnboarding::refreshProxyButton() {
	const auto account = _accountId;
	call(u"get_config"_q, { account, u"proxy_enabled"_q }, [=](QJsonObject reply) {
		if (!HasError(reply) && account == _accountId) {
			setProxyButtonState(reply.value(u"result"_q).toString() == u"1"_q);
		}
	});
}

void DeltaOnboarding::saveProxy(QString url, Fn<void(bool)> done) {
	if (setupBusy() || _accountId == 0) {
		if (done) {
			done(false);
		}
		return;
	}
	const auto account = _accountId;
	const auto enabled = !url.isEmpty();
	if (enabled) {
		url = CoreProxyLink(std::move(url));
		if (url.isEmpty()) {
			if (done) {
				done(false);
			} else {
				setStatus(u"Enter a supported proxy address."_q);
			}
			return;
		}
	}
	lockSetup();
	const auto finish = [=](QJsonObject reply) {
		unlockSetup();
		const auto saved = Delta::ProfileSetupAcked(reply);
		if (saved) {
			setProxyButtonState(enabled);
			setStatus(QString());
		} else {
			refreshProxyButton();
		}
		if (done) {
			done(saved);
		} else if (!saved) {
			setStatus(u"Could not save proxy settings."_q);
		}
	};
	if (enabled) {
		// Core validates the URL and promotes it to the front of the saved list.
		call(u"set_config_from_qr"_q, { account, std::move(url) }, finish);
	} else {
		call(u"set_config"_q, { account, u"proxy_enabled"_q, u"0"_q }, finish);
	}
}

void DeltaOnboarding::pumpEvents() {
	if (_pumping || !_rpc) {
		return;
	}
	_pumping = true;
	call(u"get_next_event"_q, {}, crl::guard(this, [=](QJsonObject reply) {
		_pumping = false;
		if (HasError(reply)) {
			QTimer::singleShot(1000, this, [=] { pumpEvents(); });
			return;
		}
		const auto envelope = reply.value(u"result"_q).toObject();
		if (const auto text = Delta::ProfileSetupProgressStatus(
				envelope,
				_setupTable,
				_accountId)) {
			setStatus(*text);
		}
		pumpEvents();
	}));
}

void DeltaOnboarding::bootstrap() {
	const auto generation = _startup.beginDiscovery();
	if (!_rpc) {
		_startup.failDiscovery(u"Chatmail core is not running."_q);
		syncStartupUi(_startup.error);
		return;
	}
	syncStartupUi(Delta::kStartupLoading);
	Delta::ReadAccountInventory([=](QString method, QJsonArray params, DeltaRpc::Callback done) {
		call(method, params, std::move(done));
	}, [=](Delta::AccountInventory inventory) {
		if (!_startup.live(generation)) {
			return;
		}
		if (!inventory.error.isEmpty()) {
			_startup.failDiscovery(inventory.error);
			syncStartupUi(_startup.error);
			return;
		}
		_anyConfigured = !inventory.configured.empty();
		if (!_anyConfigured) {
			_startup.readyUnconfigured();
			_accountId = inventory.unconfigured;
			_accountReady = (_accountId != 0);
			syncStartupUi(QString());
			if (qEnvironmentVariableIsSet("DELTA_TEL_FORCE_OPEN") && _accountId != 0) {
				openShell(_accountId);
			}
			return;
		}
		call(u"get_selected_account_id"_q, {}, [=](QJsonObject selected) {
			if (!_startup.live(generation)) {
				return;
			}
			const auto read = Delta::ReadSelectedAccount(selected);
			if (!read.ok) {
				_startup.failDiscovery(HasError(selected)
					? RpcError(selected)
					: read.error);
				syncStartupUi(_startup.error);
				return;
			}
			const auto openId = Delta::ConfiguredOpenIdOrZero(
				inventory.configured,
				read);
			if (openId <= 0) {
				_startup.failDiscovery(Delta::kStartupInvalidSelected);
				syncStartupUi(_startup.error);
				return;
			}
			_startup.readyConfigured(openId);
			syncStartupUi(QString());
			openShell(openId);
		});
	});
}

void DeltaOnboarding::ensureFreshAccount(DeltaRpc::Callback callback) {
	if (!_startup.canCreate()) {
		const auto message = !_startup.error.isEmpty()
			? _startup.error
			: Delta::kStartupLoading;
		if (callback) {
			callback(QJsonObject{{ u"error"_q, message }});
		}
		return;
	}
	if (callback) _accountReadyCallbacks.push_back(crl::guard(this, std::move(callback)));
	if (_preparingAccount) return;
	_preparingAccount = true;
	const auto done = DeltaRpc::Callback([=](QJsonObject reply) {
		_preparingAccount = false;
		auto callbacks = std::move(_accountReadyCallbacks);
		_accountReadyCallbacks.clear();
		for (const auto &callback : callbacks) callback(reply);
	});
	if (_accountReady && _accountId != 0) {
		// Setup may have completed despite a lost acknowledgement. Never apply
		// creation settings again without confirming the account is still fresh.
		call(u"is_configured"_q, { _accountId }, [=](QJsonObject reply) {
			const auto value = reply.value(u"result"_q);
			if (done) done(!HasError(reply) && value.isBool() && !value.toBool()
				? QJsonObject()
				: QJsonObject{{ u"error"_q, u"Could not confirm an unconfigured profile. Reopen profiles before continuing."_q }});
		});
		return;
	}
	Delta::ReadAccountInventory([=](QString method, QJsonArray params, DeltaRpc::Callback callback) {
		call(method, params, std::move(callback));
	}, [=](Delta::AccountInventory inventory) {
		if (!inventory.error.isEmpty()) {
			if (done) done(QJsonObject{{ u"error"_q, inventory.error }});
			return;
		}
		if (inventory.unconfigured != 0) {
			_accountId = inventory.unconfigured;
			_accountReady = true;
			if (done) done(QJsonObject());
			return;
		}
		call(u"add_account"_q, {}, [=](QJsonObject created) {
			const auto value = created.value(u"result"_q);
			const auto id = value.toInt();
			if (!HasError(created)) {
				if (!value.isDouble() || id <= 0 || value.toDouble() != id) {
					if (done) done(QJsonObject{{ u"error"_q, u"Core returned an invalid profile identifier."_q }});
					return;
				}
				_accountId = id;
				_accountReady = true;
			}
			if (done) done(std::move(created));
		});
	});
}

void DeltaOnboarding::showAlternative() {
	if (setupMutationBlocked()) {
		if (_startup.completedOpen()) {
			return;
		}
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	ensureFreshAccount([=](QJsonObject reply) {
		if (setupMutationBlocked()) {
			return;
		}
		if (HasError(reply)) {
			setStatus(RpcError(reply));
			return;
		}
		AskChoice(u"I Already Have a Profile"_q, {
			{ u"Add as Second Device"_q, crl::guard(this, [=] {
				askSecondDevice();
			}) },
			{ u"Restore from Backup"_q, crl::guard(this, [=] {
				chooseBackup();
			}) },
			{ u"Import from Delta Chat Desktop"_q, crl::guard(this, [=] {
				if (setupMutationBlocked()) {
					setStatus(Delta::kProfileSetupBusy);
					return;
				}
				QString detected;
				for (const auto &candidate : CandidateDeltaChatDesktopAccountDirs()) {
					const auto norm = NormalizeDeltaChatAccountsDir(candidate);
					if (!norm.isEmpty() && !FindSourceAccountDbs(norm).isEmpty()) {
						detected = norm;
						break;
					}
				}
				const auto weak = base::make_weak(this);
				const auto startImportFromDir = std::make_shared<Fn<void(QString)>>();
				*startImportFromDir = [=](QString accountsDir) {
					const auto self = weak.get();
					if (!self || self->setupMutationBlocked()) {
						return;
					}
					const auto norm = NormalizeDeltaChatAccountsDir(accountsDir);
					const auto sourceDbs = norm.isEmpty()
						? QStringList()
						: FindSourceAccountDbs(norm);
					if (sourceDbs.isEmpty()) {
						self->setStatus(u"No Delta Chat Desktop profiles found in that folder."_q);
						return;
					}
					const auto count = sourceDbs.size();
					Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
						box->setTitle(rpl::single(u"Import from Delta Chat Desktop"_q));
						const auto msg = (count == 1)
							? u"Found 1 profile in:\n%1\n\nDeltagram will copy your profile without modifying Delta Chat Desktop. Please make sure Delta Chat Desktop is closed first."_q.arg(norm)
							: u"Found %1 profiles in:\n%2\n\nDeltagram will copy your profiles without modifying Delta Chat Desktop. Please make sure Delta Chat Desktop is closed first."_q.arg(count).arg(norm);
						box->addRow(
							object_ptr<Ui::FlatLabel>(box, msg, st::boxLabel),
							st::boxRowPadding);
						box->addLeftButton(rpl::single(u"Choose Folder…"_q), [=] {
							box->closeBox();
							const auto picked = QFileDialog::getExistingDirectory(
								weak.get(),
								u"Select Delta Chat Desktop Folder"_q,
								norm);
							if (!picked.isEmpty()) {
								(*startImportFromDir)(picked);
							}
						});
						box->addButton(rpl::single(u"Import"_q), [=] {
							box->closeBox();
							const auto s = weak.get();
							if (!s || s->setupMutationBlocked()) {
								return;
							}
							s->lockSetup();
							s->setStatus(u"Copying profiles from Delta Chat Desktop…"_q);
							const auto stagingRoot = Delta::ResolveCoreAccountsPath()
								+ u"/.electron-import-"_q
								+ QUuid::createUuid().toString(QUuid::WithoutBraces);
							struct StagedAccount {
								QString dbPath;
								QString stickersDir;
							};
							crl::async([=] {
								QString copyError;
								const auto lockPath = norm + u"/accounts.lock"_q;
#ifndef Q_OS_WIN
								int lockFd = -1;
								if (QFileInfo::exists(lockPath)) {
									lockFd = ::open(
										QFile::encodeName(lockPath).constData(),
										O_RDONLY);
									if (lockFd >= 0) {
										if (::flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
											const auto err = errno;
											::close(lockFd);
											lockFd = -1;
											copyError = (err == EWOULDBLOCK)
												? u"Delta Chat Desktop is currently running. Please close it first and try again."_q
												: u"Could not lock Delta Chat Desktop accounts folder."_q;
										}
									}
								}
#else // !Q_OS_WIN
								QLockFile winLock(lockPath);
								if (QFileInfo::exists(lockPath) && !winLock.tryLock(100)) {
									copyError = u"Delta Chat Desktop is currently running. Please close it first and try again."_q;
								}
#endif // Q_OS_WIN
								QVector<StagedAccount> staged;
								if (copyError.isEmpty()) {
									if (!QDir().mkpath(stagingRoot)) {
										copyError = u"Could not create temporary staging folder."_q;
									}
								}
								if (copyError.isEmpty()) {
									for (auto i = 0; i < sourceDbs.size(); ++i) {
										const auto srcDir = QFileInfo(sourceDbs[i]).absolutePath();
										const auto dstDir = stagingRoot + '/' + QString::number(i + 1);
										if (!QDir().mkpath(dstDir)) {
											copyError = u"Could not prepare staging directory."_q;
											break;
										}
										for (const auto &fname : { u"dc.db"_q, u"dc.db-wal"_q, u"dc.db-shm"_q }) {
											const auto srcFile = srcDir + '/' + fname;
											if (QFileInfo::exists(srcFile)) {
												if (!QFile::copy(srcFile, dstDir + '/' + fname)) {
													copyError = u"Failed to copy profile database."_q;
													break;
												}
											}
										}
										if (!copyError.isEmpty()) {
											break;
										}
										const auto blobsSrc = srcDir + u"/dc.db-blobs"_q;
										if (QDir(blobsSrc).exists()
											&& !CopyDirectoryRecursive(blobsSrc, dstDir + u"/dc.db-blobs"_q)) {
											copyError = u"Failed to copy profile attachments."_q;
											break;
										}
										const auto stickersSrc = srcDir + u"/stickers"_q;
										staged.push_back(StagedAccount{
											.dbPath = dstDir + u"/dc.db"_q,
											.stickersDir = QDir(stickersSrc).exists()
												? stickersSrc
												: QString(),
										});
									}
								}
#ifndef Q_OS_WIN
								if (lockFd >= 0) {
									::flock(lockFd, LOCK_UN);
									::close(lockFd);
								}
#else // !Q_OS_WIN
								winLock.unlock();
#endif // Q_OS_WIN
								crl::on_main(weak, [=] {
									const auto self = weak.get();
									if (!self) {
										QDir(stagingRoot).removeRecursively();
										return;
									}
									if (!copyError.isEmpty() || staged.isEmpty()) {
										QDir(stagingRoot).removeRecursively();
										self->unlockSetup();
										self->setStatus(copyError.isEmpty()
											? u"No profiles could be copied."_q
											: copyError);
										return;
									}
									const auto importedIds = std::make_shared<QVector<int>>();
									const auto migrateNext = std::make_shared<Fn<void(int)>>();
									*migrateNext = [=](int idx) {
										const auto self = weak.get();
										if (!self) {
											QDir(stagingRoot).removeRecursively();
											return;
										}
										if (idx >= staged.size()) {
											QDir(stagingRoot).removeRecursively();
											if (importedIds->isEmpty()) {
												self->unlockSetup();
												self->setStatus(u"No profiles could be imported."_q);
												return;
											}
											const auto targetId = importedIds->front();
											const auto unusedId = self->_accountId;
											const auto finishOpen = [=] {
												const auto self = weak.get();
												if (!self) return;
												self->_accountId = targetId;
												self->_startup.markCompleted(targetId);
												self->_anyConfigured = true;
												self->_accountReady = true;
												self->setCreatingProfile(false);
												self->syncStartupUi(u"Imported from Delta Chat Desktop."_q);
												self->openShell(targetId);
											};
											if (unusedId > 0 && !importedIds->contains(unusedId)) {
												self->call(u"remove_account"_q, { unusedId }, [=](QJsonObject) {
													finishOpen();
												});
											} else {
												finishOpen();
											}
											return;
										}
										self->setStatus(u"Importing profile %1 of %2…"_q
											.arg(idx + 1)
											.arg(staged.size()));
										self->call(
											u"migrate_account"_q,
											{ staged[idx].dbPath },
											[=](QJsonObject reply) {
												const auto self = weak.get();
												if (!self) {
													QDir(stagingRoot).removeRecursively();
													return;
												}
												if (!HasError(reply)) {
													const auto newId = reply.value(u"result"_q).toInt();
													if (newId > 0) {
														importedIds->push_back(newId);
														if (!staged[idx].stickersDir.isEmpty()) {
															const auto dstStickers = Delta::ResolveCoreAccountsPath()
																+ '/' + QString::number(newId)
																+ u"/stickers"_q;
															CopyDirectoryRecursive(
																staged[idx].stickersDir,
																dstStickers);
														}
													}
												}
												(*migrateNext)(idx + 1);
											});
									};
									(*migrateNext)(0);
								});
							});
						});
						box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
					}));
				};
				if (!detected.isEmpty()) {
					(*startImportFromDir)(detected);
				} else {
					const auto picked = QFileDialog::getExistingDirectory(
						this,
						u"Select Delta Chat Desktop Folder"_q,
						QDir::homePath());
					if (!picked.isEmpty()) {
						(*startImportFromDir)(picked);
					}
				}
			}) },
		});
	});
}

void DeltaOnboarding::askSecondDevice() {
	if (setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	AskText(
		u"Add as Second Device"_q,
		u"Setup code from the other device"_q,
		u"Continue"_q,
		crl::guard(this, [=](QString code) {
			if (setupMutationBlocked() || code.isEmpty()) {
				return;
			}
			lockSetup();
			ensureFreshAccount([=](QJsonObject ready) {
				if (HasError(ready) || _accountId == 0) {
					unlockSetup();
					setStatus(HasError(ready)
						? RpcError(ready)
						: Delta::kProfileSetupUnavailable);
					return;
				}
				const auto captured = _accountId;
				_setupLease = Delta::TryAcquireProfileSetup(
					_setupTable,
					captured,
					Delta::ProfileSetupKind::Copy);
				if (!_setupLease) {
					unlockSetup();
					setStatus(Delta::kProfileSetupBusy);
					return;
				}
				setStatus(u"Copying the profile from the other device…"_q);
				const auto weak = base::make_weak(this);
				auto lease = std::move(_setupLease);
				Delta::CopyProfileBackup(
					mutationRequest(),
					std::move(lease),
					code,
					[=](Delta::ProfileSetupResult result) {
						const auto self = weak.get();
						if (!self) {
							return;
						}
						self->applySetupResult(result, u"Profile copied."_q);
					});
			});
		}));
}

void DeltaOnboarding::chooseBackup() {
	if (setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	lockSetup();
	ensureFreshAccount([=](QJsonObject ready) {
		if (HasError(ready) || _accountId == 0) {
			unlockSetup();
			setStatus(HasError(ready)
				? RpcError(ready)
				: Delta::kProfileSetupUnavailable);
			return;
		}
		const auto captured = _accountId;
		_setupLease = Delta::TryAcquireProfileSetup(
			_setupTable,
			captured,
			Delta::ProfileSetupKind::Import);
		if (!_setupLease) {
			unlockSetup();
			setStatus(Delta::kProfileSetupBusy);
			return;
		}
		FileDialog::GetOpenPath(
			this,
			u"Restore from Backup"_q,
			u"Backup (*.tar *.bak)"_q,
			crl::guard(this, [=](FileDialog::OpenResult &&result) {
				if (result.paths.isEmpty()) {
					unlockSetup();
					return;
				}
				if (_accountId != captured
					|| !_setupLease
					|| _setupLease->accountId != captured) {
					unlockSetup();
					setStatus(Delta::kProfileSetupUnavailable);
					return;
				}
				askBackupPassphrase(captured, result.paths.front());
			}),
			crl::guard(this, [=] {
				unlockSetup();
			}));
	});
}

void DeltaOnboarding::askBackupPassphrase(int accountId, const QString &path) {
	const auto weak = base::make_weak(this);
	const auto consumed = std::make_shared<bool>(false);
	_controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_delta_backup_passphrase_title());
		box->boxClosing() | rpl::on_next([=] {
			if (!*consumed) {
				*consumed = true;
				if (const auto self = weak.get()) {
					self->unlockSetup();
				}
			}
		}, box->lifetime());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_delta_backup_passphrase_about(),
			st::boxLabel));
		const auto row = box->addRow(object_ptr<Ui::RpWidget>(box));
		row->resize(row->width(), st::defaultInputField.heightMin);
		const auto password = Ui::CreateChild<Ui::PasswordInput>(
			row,
			st::defaultInputField,
			tr::lng_delta_backup_passphrase_placeholder());
		password->setInputMethodHints(Qt::ImhSensitiveData
			| Qt::ImhNoPredictiveText | Qt::ImhHiddenText);
		row->widthValue() | rpl::on_next([=](int width) {
			password->resize(width, password->height());
		}, password->lifetime());
		const auto submit = [=] {
			if (*consumed) {
				return;
			}
			*consumed = true;
			const auto secret = password->getLastText();
			box->closeBox();
			const auto self = weak.get();
			if (!self) {
				return;
			}
			if (self->_accountId != accountId || !self->_setupLease
				|| self->_setupLease->accountId != accountId) {
				self->unlockSetup();
				self->setStatus(Delta::kProfileSetupUnavailable);
				return;
			}
			self->setStatus(u"Restoring profile…"_q);
			auto lease = std::move(self->_setupLease);
			Delta::ImportProfileBackup(
				self->mutationRequest(),
				std::move(lease),
				path,
				[weak](Delta::ProfileSetupResult result) {
					if (const auto self = weak.get()) {
						self->applySetupResult(result, u"Profile restored."_q);
					}
				},
				secret);
		};
		QObject::connect(password, &Ui::PasswordInput::submitted,
			password, [=](Qt::KeyboardModifiers) { submit(); });
		box->setFocusCallback([=] { password->setFocusFast(); });
		box->addButton(tr::lng_delta_backup_restore_continue(), submit);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void DeltaOnboarding::showOtherServer() {
	if (setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	AskChoice(u"Use Other Server"_q, {
		{ u"Use Madmail"_q, crl::guard(this, [=] {
			askMadmailServer();
		}) },
		{ u"List Chatmail Servers"_q, [] {
			File::OpenUrl(kRelaysUrl);
		} },
		{ u"Use Classic Email as Relay"_q, crl::guard(this, [=] {
			showClassicLogin();
		}) },
		{ u"Enter Invitation Code"_q, crl::guard(this, [=] {
			askInvitation();
		}) },
	});
}

void DeltaOnboarding::askMadmailServer() {
	const auto previous = QUrl(_madmailEndpoint).toDisplayString(QUrl::RemovePath);
	const auto submit = crl::guard(this, [=](QString endpoint) {
		registerMadmail(std::move(endpoint));
	});
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Use Madmail"_q));
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"Madmail server address"_q),
			previous));
		const auto hint = u"IMAP and SMTP setup is automatic."_q;
		const auto guidance = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			hint,
			st::aboutLabel));
		const auto create = [=] {
			const auto address = field->getLastText().trimmed();
			auto url = QUrl(
				address.contains(u"://"_q) ? address : u"https://"_q + address,
				QUrl::StrictMode);
			const auto path = url.path();
			if (!url.isValid()
				|| url.scheme() != u"https"_q
				|| url.host().isEmpty()
				|| !url.userInfo().isEmpty()
				|| url.hasQuery()
				|| url.hasFragment()
				|| (path != u"/"_q && path != u"/new"_q && !path.isEmpty())) {
				guidance->setText(u"Enter a hostname or HTTPS address."_q);
				guidance->setTextColorOverride(st::boxTextFgError->c);
				field->showError();
				return;
			}
			url.setPath(u"/new"_q);
			const auto endpoint = url.toString(QUrl::FullyEncoded);
			box->closeBox();
			submit(endpoint);
		};
		const auto createButton = box->addButton(rpl::single(u"test & use"_q), create);
		createButton->setDisabled(previous.isEmpty());
		field->changes() | rpl::on_next([=] {
			guidance->setText(hint);
			guidance->setTextColorOverride(std::nullopt);
			createButton->setDisabled(field->getLastText().trimmed().isEmpty());
		}, field->lifetime());
		field->submits() | rpl::on_next(create, field->lifetime());
		box->setFocusCallback([=] { field->setFocusFast(); });
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void DeltaOnboarding::askInvitation() {
	if (setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	AskText(
		u"Enter Invitation Code"_q,
		u"Invitation or server code"_q,
		u"Continue"_q,
		crl::guard(this, [=](QString code) {
			if (setupMutationBlocked() || code.isEmpty()) {
				return;
			}
			lockSetup();
			ensureFreshAccount([=](QJsonObject ready) {
				if (HasError(ready) || _accountId == 0) {
					unlockSetup();
					setStatus(HasError(ready)
						? RpcError(ready)
						: Delta::kProfileSetupUnavailable);
					return;
				}
				const auto captured = _accountId;
				_setupLease = Delta::TryAcquireProfileSetup(
					_setupTable,
					captured,
					Delta::ProfileSetupKind::Create);
				if (!_setupLease) {
					unlockSetup();
					setStatus(Delta::kProfileSetupBusy);
					return;
				}
				setStatus(u"Creating profile…"_q);
				const auto weak = base::make_weak(this);
				auto lease = std::move(_setupLease);
				Delta::CommitProfileSetup(
					mutationRequest(),
					std::move(lease),
					u"init_transports"_q,
					{ captured, code },
					[=](Delta::ProfileSetupResult result) {
						const auto self = weak.get();
						if (!self) {
							return;
						}
						self->applySetupResult(result, u"Profile created."_q);
					});
			});
		}));
}

void DeltaOnboarding::showClassicLogin() {
	if (setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	const auto weak = base::make_weak(this);
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Use Classic Email as Relay"_q));
		const auto side = st::boxRowPadding.left();
		const auto skip = st::defaultVerticalListSkip;
		const auto fieldPad = style::margins(side, 0, side, skip * 2);

		const auto email = box->addRow(
			object_ptr<Ui::InputField>(
				box,
				st::defaultInputField,
				rpl::single(u"Email Address"_q)),
			fieldPad);
		const auto passwordRow = box->addRow(
			object_ptr<Ui::RpWidget>(box),
			fieldPad);
		passwordRow->resize(
			passwordRow->width(),
			st::defaultInputField.heightMin);
		const auto password = Ui::CreateChild<Ui::PasswordInput>(
			passwordRow,
			st::defaultInputField,
			rpl::single(u"Password"_q));
		passwordRow->widthValue(
		) | rpl::on_next([=](int width) {
			password->resize(width, password->height());
		}, password->lifetime());

		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Leave More Options blank to detect IMAP and SMTP settings automatically. "
				u"Do not use an address you're using in another app."_q,
				st::boxDividerLabel),
			style::margins(side, skip, side, skip * 2));

		const auto more = box->addRow(
			object_ptr<Ui::SettingsButton>(
				box,
				rpl::single(u"More Options"_q),
				st::settingsButtonNoIcon),
			style::margins());
		const auto advanced = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				box,
				object_ptr<Ui::VerticalLayout>(box)),
			style::margins());
		advanced->hide(anim::type::instant);
		const auto inner = advanced->entity();
		const auto addField = [=](const QString &placeholder) {
			return inner->add(
				object_ptr<Ui::InputField>(
					inner,
					st::defaultInputField,
					rpl::single(placeholder)),
				fieldPad);
		};
		const auto addSecurity = [=](const QString &label) {
			const auto selected = inner->lifetime().make_state<rpl::variable<int>>(0);
			const auto button = Settings::AddButtonWithLabel(
				inner,
				rpl::single(label),
				selected->value() | rpl::map([](int index) {
					return kMailSecurityOptions[index].label + u"  ▾"_q;
				}),
				st::settingsButtonNoIcon);
			button->setIsMenuButton(true);
			button->setFocusPolicy(Qt::StrongFocus);
			const auto menu = button->lifetime().make_state<
				base::unique_qptr<Ui::PopupMenu>>();
			button->setClickedCallback([=] {
				*menu = base::make_unique_q<Ui::PopupMenu>(
					button,
					st::popupMenuWithIcons);
				(*menu)->setForceWidth(button->width());
				for (auto i = 0; i != int(kMailSecurityOptions.size()); ++i) {
					(*menu)->addAction(
						kMailSecurityOptions[i].label,
						[=] { *selected = i; },
						(selected->current() == i) ? &st::menuIconSelect : nullptr);
				}
				(*menu)->popup(button->mapToGlobal(QPoint(0, button->height())));
			});
			return selected;
		};
		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(inner, rpl::single(u"Inbox"_q));
		const auto imapUser = addField(u"IMAP login"_q);
		const auto imapServer = addField(u"IMAP server"_q);
		const auto imapPort = addField(u"IMAP port"_q);
		const auto imapSecurity = addSecurity(u"IMAP security"_q);
		Ui::AddSkip(inner);
		Ui::AddDivider(inner);
		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(inner, rpl::single(u"Outbox"_q));
		const auto smtpUser = addField(u"SMTP login"_q);
		const auto smtpPassword = addField(u"SMTP password"_q);
		const auto smtpServer = addField(u"SMTP server"_q);
		const auto smtpPort = addField(u"SMTP port"_q);
		const auto smtpSecurity = addSecurity(u"SMTP security"_q);
		Ui::AddSkip(inner);

		more->setClickedCallback([=] {
			advanced->toggle(!advanced->toggled(), anim::type::normal);
		});

		const auto submit = [=] {
			const auto address = email->getLastText().trimmed();
			if (address.isEmpty()) {
				email->showError();
				return;
			}
			if (password->getLastText().isEmpty()) {
				password->showError();
				return;
			}
			QJsonObject param;
			param.insert(QStringLiteral("addr"), address);
			param.insert(QStringLiteral("password"), password->getLastText());
			const auto put = [&](const QString &text, const QString &key, bool port) {
				const auto trimmed = text.trimmed();
				if (trimmed.isEmpty()) {
					return;
				}
				if (port) {
					param.insert(key, trimmed.toInt());
				} else {
					param.insert(key, trimmed);
				}
			};
			put(imapUser->getLastText(), u"imapUser"_q, false);
			put(imapServer->getLastText(), u"imapServer"_q, false);
			put(imapPort->getLastText(), u"imapPort"_q, true);
			put(kMailSecurityOptions[imapSecurity->current()].value, u"imapSecurity"_q, false);
			put(smtpUser->getLastText(), u"smtpUser"_q, false);
			put(smtpPassword->getLastText(), u"smtpPassword"_q, false);
			put(smtpServer->getLastText(), u"smtpServer"_q, false);
			put(smtpPort->getLastText(), u"smtpPort"_q, true);
			put(kMailSecurityOptions[smtpSecurity->current()].value, u"smtpSecurity"_q, false);
			box->closeBox();
			const auto strong = weak.get();
			if (!strong || strong->setupMutationBlocked()) {
				return;
			}
			strong->lockSetup();
			strong->ensureFreshAccount([=](QJsonObject ready) {
				const auto self = weak.get();
				if (!self) {
					return;
				}
				if (HasError(ready) || self->_accountId == 0) {
					self->unlockSetup();
					self->setStatus(HasError(ready)
						? RpcError(ready)
						: Delta::kProfileSetupUnavailable);
					return;
				}
				const auto captured = self->_accountId;
				self->_setupLease = Delta::TryAcquireProfileSetup(
					self->_setupTable,
					captured,
					Delta::ProfileSetupKind::Create);
				if (!self->_setupLease) {
					self->unlockSetup();
					self->setStatus(Delta::kProfileSetupBusy);
					return;
				}
				const auto lease = std::move(self->_setupLease);
				const auto request = self->mutationRequest();
				const auto fail = [=](QString error) {
					Delta::ReleaseProfileSetup(lease);
					const auto self = weak.get();
					if (!self) {
						return;
					}
					self->unlockSetup();
					self->setStatus(error);
				};
				const auto start = [=] {
					const auto self = weak.get();
					if (self) {
						self->setStatus(u"Contacting the mail server…"_q);
					}
					Delta::CommitProfileSetup(
						request,
						lease,
						u"add_or_update_transport"_q,
						{ captured, param },
						[=](Delta::ProfileSetupResult result) {
							const auto self = weak.get();
							if (!self) {
								return;
							}
							self->applySetupResult(result, u"Profile created."_q);
						});
				};
				const auto name = self->_name->getLastText().trimmed();
				if (name.isEmpty()) {
					start();
					return;
				}
				request(
					u"set_config"_q,
					{ captured, u"displayname"_q, name },
					[=](QJsonObject reply) {
						if (HasError(reply)) {
							fail(RpcError(reply));
							return;
						}
						start();
					});
			});
		};
		email->submits() | rpl::on_next([=] {
			password->setFocus();
		}, email->lifetime());
		QObject::connect(
			password,
			&Ui::PasswordInput::submitted,
			password,
			[=](Qt::KeyboardModifiers) { submit(); });
		box->setFocusCallback([=] {
			email->setFocusFast();
		});
		box->addButton(rpl::single(u"Continue"_q), submit);
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

std::shared_ptr<Delta::ProfileSetupAvatarFile> DeltaOnboarding::saveAvatar() const {
	if (_avatar.isNull()) {
		return nullptr;
	}
	auto bytes = QByteArray();
	QBuffer buffer(&bytes);
	if (!buffer.open(QIODevice::WriteOnly)
		|| !_avatar.save(&buffer, "PNG")
		|| bytes.isEmpty()) {
		return nullptr;
	}
	return Delta::StageProfileSetupAvatar(bytes);
}

void DeltaOnboarding::updateSetupLock() {
	const auto mutating = _creatingProfile || _handedOver;
	const auto allowCreate = _startup.canCreate();
	_next->setDisabled(mutating || !_startup.nextEnabled());
	_alternative->setDisabled(mutating || !allowCreate);
	_otherServer->setDisabled(mutating || !allowCreate);
	_dismissMadmail->setDisabled(mutating || !allowCreate);
	_back->setDisabled(mutating);
	_menuButton->setDisabled(mutating || !allowCreate);
	_proxyButton->setDisabled(mutating || !allowCreate || _accountId == 0);
	_name->setDisabled(mutating || !allowCreate);
	_photo->setDisabled(mutating || !allowCreate);
}

void DeltaOnboarding::setCreatingProfile(bool creating) {
	_creatingProfile = creating;
	updateSetupLock();
}

void DeltaOnboarding::lockSetup() {
	setCreatingProfile(true);
}

void DeltaOnboarding::unlockSetup() {
	Delta::ReleaseProfileSetup(_setupLease);
	_setupLease.reset();
	setCreatingProfile(false);
}

bool DeltaOnboarding::setupBusy() const {
	return _creatingProfile || _handedOver;
}

bool DeltaOnboarding::setupMutationBlocked() const {
	if (!_startup.canCreate() || setupBusy()) {
		return true;
	}
	return _setupTable
		&& _accountId > 0
		&& Delta::ProfileSetupBlocksMutation(_setupTable, _accountId);
}

Delta::AccountInventoryRequest DeltaOnboarding::mutationRequest() const {
	// WHY: import/create writes must finish after this widget dies so a live
	// window cannot drop Core mutation ownership while the shared RPC continues.
	if (_keep) {
		return Delta::MakeOwnedProfileSetupRequest(_keep);
	}
	const auto rpc = _rpc;
	return [rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
		if (!rpc) {
			if (done) {
				done(QJsonObject{{ u"error"_q, u"Chatmail core is not running."_q }});
			}
			return;
		}
		rpc->call(method, params, std::move(done));
	};
}

void DeltaOnboarding::applySetupResult(
		const Delta::ProfileSetupResult &result,
		const QString &successText) {
	const auto captured = result.accountId;
	if (Delta::ProfileSetupShouldOpen(result, captured)
		&& captured == _accountId) {
		_startup.markCompleted(captured);
		_anyConfigured = true;
		_accountReady = true;
		Delta::ReleaseProfileSetup(_setupLease);
		_setupLease.reset();
		setCreatingProfile(false);
		syncStartupUi(result.outcome == Delta::ProfileSetupOutcome::Succeeded
			? successText
			: result.error);
		openShell(captured);
		return;
	}
	if (Delta::ProfileSetupCanRetryMutation(result, captured)
		&& captured == _accountId) {
		_startup.readyUnconfigured();
		unlockSetup();
		syncStartupUi(result.error);
		return;
	}
	Delta::ReleaseProfileSetup(_setupLease);
	_setupLease.reset();
	setCreatingProfile(false);
	if (captured != 0 && captured != _accountId) {
		setStatus(Delta::kProfileSetupUnavailable);
		return;
	}
	setStatus(result.error.isEmpty()
		? Delta::kProfileSetupUnreadable
		: result.error);
}

void DeltaOnboarding::registerMadmail(QString endpoint) {
	if (_pendingMadmailAccountId || setupMutationBlocked()) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	const auto url = QUrl(endpoint);
	fadeProfileChange([=] {
		lockSetup();
		_madmailEndpoint = endpoint;
		_madmailServer->setText(u"Madmail: %1"_q.arg(
			url.toDisplayString(QUrl::RemovePath)));
		applyPage();
		setStatus(u"Creating account on %1…"_q.arg(url.host()));
	});
	ensureFreshAccount([=](QJsonObject ready) {
		if (HasError(ready) || _accountId == 0) {
			unlockSetup();
			setStatus(HasError(ready)
				? RpcError(ready)
				: Delta::kProfileSetupUnavailable);
			return;
		}
		const auto captured = _accountId;
		auto lease = Delta::TryAcquireProfileSetup(
			_setupTable,
			captured,
			Delta::ProfileSetupKind::Create);
		if (!lease) {
			unlockSetup();
			setStatus(Delta::kProfileSetupBusy);
			return;
		}
		const auto weak = base::make_weak(this);
		Delta::CommitProfileSetup(
			mutationRequest(),
			std::move(lease),
			u"init_transports"_q,
			{ captured, u"DCACCOUNT:"_q + endpoint },
			[=](Delta::ProfileSetupResult result) {
				const auto self = weak.get();
				if (!self) {
					return;
				}
				if (!Delta::ProfileSetupShouldOpen(result, self->_accountId)) {
					if (!result.error.isEmpty()) {
						result.error = MadmailSetupError(result.error);
					}
					self->applySetupResult(result, u"Profile created."_q);
					return;
				}
				self->fadeProfileChange([=] {
					self->_pendingMadmailAccountId = captured;
					self->unlockSetup();
					self->applyPage();
					self->setStatus(u"Madmail account ready. Enter your name to continue."_q);
					self->setInnerFocus();
				});
			});
	});
}

void DeltaOnboarding::dismissMadmail() {
	if (setupBusy() || !_startup.canCreate() || _madmailEndpoint.isEmpty()) {
		return;
	}
	const auto clear = [=] {
		fadeProfileChange([=] {
			_madmailEndpoint.clear();
			applyPage();
			setStatus(QString());
			setInnerFocus();
		});
	};
	const auto pending = _pendingMadmailAccountId;
	if (!pending) {
		clear();
		return;
	}
	lockSetup();
	setStatus(u"Removing pending Madmail profile…"_q);
	mutationRequest()(u"remove_account"_q, { pending }, crl::guard(this, [=](
			QJsonObject reply) {
		if (!Delta::ProfileSetupAcked(reply)) {
			unlockSetup();
			const auto error = RpcError(reply);
			setStatus(error.isEmpty() ? Delta::kProfileSetupUnconfirmed : error);
			return;
		}
		Delta::ProfileSetupNoteOpened(_setupTable, pending);
		_pendingMadmailAccountId = 0;
		_accountId = 0;
		_accountReady = false;
		setProxyButtonState(false);
		unlockSetup();
		clear();
		ensureFreshAccount([=](QJsonObject ready) {
			updateSetupLock();
			if (HasError(ready)) {
				setStatus(RpcError(ready));
			} else {
				refreshProxyButton();
			}
		});
	}));
}

void DeltaOnboarding::saveProfileDetails(
		int accountId,
		const QString &name,
		Fn<void(QString)> done) {
	const auto avatar = saveAvatar();
	const auto team = _teamProfile;
	const auto request = mutationRequest();
	const auto markTeam = [=] {
		if (!team) {
			done({});
			return;
		}
		request(
			u"set_config"_q,
			{ accountId, u"team_profile"_q, u"1"_q },
			[=](QJsonObject reply) {
				done(HasError(reply) ? RpcError(reply) : QString());
			});
	};
	const auto setAvatar = [=] {
		if (!avatar) {
			markTeam();
			return;
		}
		request(
			u"set_config"_q,
			{ accountId, u"selfavatar"_q, avatar->path() },
			[avatar, done, markTeam](QJsonObject reply) {
				if (HasError(reply)) {
					done(RpcError(reply));
					return;
				}
				markTeam();
			});
	};
	request(
		u"set_config"_q,
		{ accountId, u"displayname"_q, name },
		[=](QJsonObject reply) {
			if (HasError(reply)) {
				done(RpcError(reply));
				return;
			}
			setAvatar();
		});
}

void DeltaOnboarding::createProfile() {
	const auto pending = _pendingMadmailAccountId;
	if (!pending && _startup.primaryAction() == Delta::StartupState::Action::OpenKnown) {
		openShell(_startup.knownAccountId);
		return;
	}
	if (setupBusy() || (!pending && setupMutationBlocked())) {
		setStatus(Delta::kProfileSetupBusy);
		return;
	}
	if (!pending && !_madmailEndpoint.isEmpty()) {
		registerMadmail(_madmailEndpoint);
		return;
	}
	const auto name = _name->getLastText().trimmed();
	if (name.isEmpty()) {
		_name->showError();
		return;
	}
	lockSetup();
	if (pending) {
		setStatus(u"Saving profile…"_q);
		saveProfileDetails(pending, name, crl::guard(this, [=](QString error) {
			unlockSetup();
			if (!error.isEmpty()) {
				setStatus(error);
				return;
			}
			_anyConfigured = true;
			_startup.markCompleted(pending);
			openShell(pending);
		}));
		return;
	}
	setStatus(u"Creating profile…"_q);
	ensureFreshAccount([=](QJsonObject ready) {
		if (HasError(ready) || _accountId == 0) {
			unlockSetup();
			setStatus(HasError(ready)
				? RpcError(ready)
				: u"No profile yet."_q);
			return;
		}
		const auto captured = _accountId;
		_setupLease = Delta::TryAcquireProfileSetup(
			_setupTable,
			captured,
			Delta::ProfileSetupKind::Create);
		if (!_setupLease) {
			unlockSetup();
			setStatus(Delta::kProfileSetupBusy);
			return;
		}
		const auto lease = _setupLease;
		const auto request = mutationRequest();
		const auto weak = base::make_weak(this);
		saveProfileDetails(captured, name, [=](QString error) {
			if (!error.isEmpty()) {
				Delta::ReleaseProfileSetup(lease);
				if (const auto self = weak.get()) {
					self->unlockSetup();
					self->setStatus(error);
				}
				return;
			}
			Delta::CommitProfileSetup(
				request,
				lease,
				u"init_transports"_q,
				{ captured, QJsonValue() },
				[=](Delta::ProfileSetupResult result) {
					if (const auto self = weak.get()) {
						self->applySetupResult(result, u"Profile created."_q);
					}
				});
		});
	});
}
