/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "delta/account_inventory.h"
#include "delta/delta_rpc.h"
#include "delta/startup_state.h"
#include "base/object_ptr.h"
#include "base/unique_qptr.h"
#include "ui/effects/animations.h"
#include "ui/rp_widget.h"

#include <QImage>
#include <QJsonArray>
#include <QList>
#include <QPixmap>

#include <memory>

namespace Window {
class Controller;
} // namespace Window

namespace Main {
class Account;
} // namespace Main

namespace Ui {
class FlatLabel;
class InputField;
class IconButton;
class LinkButton;
class PopupMenu;
class RoundButton;
class UserpicButton;
} // namespace Ui

namespace Delta {
struct ProfileSetupTable;
struct ProfileSetupLease;
struct ProfileSetupResult;
class ProfileSetupAvatarFile;
} // namespace Delta

class DeltaOnboarding final : public Ui::RpWidget {
public:
	DeltaOnboarding(
		QWidget *parent,
		not_null<Window::Controller*> controller,
		not_null<Main::Account*> account,
		std::shared_ptr<DeltaRpc> existing = nullptr);
	~DeltaOnboarding();

	void setInnerFocus();
	void setFinishedCallback(Fn<void()> callback);
	void animateInFrom(QPixmap fromCache);

protected:
	bool eventFilter(QObject *object, QEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;

private:
	enum class Page {
		Welcome,
		Profile,
	};

	void createControls();
	void startBackend();
	void bootstrap();
	void pumpEvents();
	void applyPage();
	void updateControlsGeometry();
	void updateTexts();
	void paintCover(QPainter &p);

	[[nodiscard]] int contentLeft() const;
	[[nodiscard]] int contentTop() const;

	void showWelcome();
	void showProfile();
	void goBack();
	void startPageTransition(Page target, bool forward);
	void finishPageTransition();
	void setTransitionChildrenHidden(bool hidden);
	void fadeProfileChange(Fn<void()> change);
	void finishProfileFade();
	void activatePrimary();
	void syncStartupUi(const QString &status);
	void showMenu();
	void showAlternative();
	void showOtherServer();
	void askMadmailServer();
	void registerMadmail(QString endpoint);
	void dismissMadmail();
	void showClassicLogin();
	void toggleTeamProfile();
	void askProxy();
	void addProxy(int account);
	void refreshProxyButton();
	void setProxyButtonState(bool enabled);
	void saveProxy(QString url, Fn<void(bool)> done = nullptr);
	void chooseDataFolder();
	void createProfile();
	void saveProfileDetails(int accountId, const QString &name, Fn<void(QString)> done);
	void setCreatingProfile(bool creating);
	void updateSetupLock();
	void lockSetup();
	void unlockSetup();
	void applySetupResult(
		const Delta::ProfileSetupResult &result,
		const QString &successText);
	void openShell(int accountId);
	void chooseBackup();
	void askBackupPassphrase(int accountId, const QString &path);
	void askSecondDevice();
	void askInvitation();
	void ensureFreshAccount(DeltaRpc::Callback done);
	void setStatus(const QString &text);
	void closeLive();
	void call(
		const QString &method,
		const QJsonArray &params,
		DeltaRpc::Callback done);
	[[nodiscard]] bool setupBusy() const;
	[[nodiscard]] bool setupMutationBlocked() const;
	[[nodiscard]] Delta::AccountInventoryRequest mutationRequest() const;
	[[nodiscard]] std::shared_ptr<Delta::ProfileSetupAvatarFile> saveAvatar() const;

	const not_null<Window::Controller*> _controller;
	const not_null<Main::Account*> _account;
	DeltaRpc *_rpc = nullptr;
	std::shared_ptr<DeltaRpc> _keep;
	bool _live = false;
	Fn<void()> _finished;
	int _accountId = 0;
	bool _anyConfigured = false;
	bool _accountReady = false;
	bool _preparingAccount = false;
	bool _creatingProfile = false;
	std::shared_ptr<Delta::ProfileSetupTable> _setupTable;
	std::shared_ptr<Delta::ProfileSetupLease> _setupLease;
	Delta::StartupState _startup;
	QList<DeltaRpc::Callback> _accountReadyCallbacks;
	bool _teamProfile = false;
	QString _madmailEndpoint;
	int _pendingMadmailAccountId = 0;
	bool _pumping = false;
	Page _page = Page::Welcome;
	QImage _cover;
	QImage _avatar;
	QPixmap _transitionFrom;
	QPixmap _transitionTo;
	bool _transitionForward = true;
	Ui::Animations::Simple _pageTransition;
	base::unique_qptr<Ui::RpWidget> _profileFadeOverlay;
	Ui::Animations::Simple _profileFade;

	object_ptr<Ui::FlatLabel> _title = { nullptr };
	object_ptr<Ui::FlatLabel> _description = { nullptr };
	object_ptr<Ui::FlatLabel> _status = { nullptr };
	object_ptr<Ui::RoundButton> _next = { nullptr };
	object_ptr<Ui::LinkButton> _alternative = { nullptr };
	object_ptr<Ui::FlatLabel> _relayNotice = { nullptr };
	object_ptr<Ui::FlatLabel> _madmailServer = { nullptr };
	object_ptr<Ui::IconButton> _dismissMadmail = { nullptr };
	object_ptr<Ui::LinkButton> _privacy = { nullptr };
	object_ptr<Ui::LinkButton> _otherServer = { nullptr };
	object_ptr<Ui::IconButton> _back = { nullptr };
	object_ptr<Ui::IconButton> _proxyButton = { nullptr };
	object_ptr<Ui::RoundButton> _menuButton = { nullptr };
	object_ptr<Ui::UserpicButton> _photo = { nullptr };
	object_ptr<Ui::InputField> _name = { nullptr };
	base::unique_qptr<Ui::PopupMenu> _menu;
	bool _handedOver = false;

};
