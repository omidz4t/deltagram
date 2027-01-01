/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_boxes.h"
#include "delta/profile_return.h"
#include "delta/profile_pause.h"

#include "boxes/abstract_box.h"
#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "data/data_thread.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "data/data_photo.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "ui/controls/userpic_button.h"
#include "ui/image/image_location_factory.h"
#include "styles/style_info.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/menu/menu_item_base.h"
#include "ui/boxes/confirm_box.h"
#include "styles/style_menu_icons.h"
#include "ui/empty_userpic.h"
#include "styles/style_dialogs.h"
#include <QtGui/QPainterPath>
#include <QtWidgets/QTextEdit>
#include "delta/delta_bridge.h"
#include "delta/delta_rpc.h"
#include "chat_helpers/compose/compose_show.h"
#include "delta/group_info.h"
#include "delta/core_profile_actions.h"
#include "delta/media_identity.h"
#include "rpl/variable.h"
#include "base/event_filter.h"
#include "core/application.h"
#include "core/ui_integration.h"
#include "core/file_utilities.h"
#include "delta/account_backend.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "dialogs/dialogs_key.h"
#include "storage/storage_account.h"
#include "ui/chat/attach/attach_bot_downloads.h"
#include "ui/chat/attach/attach_bot_webview.h"
#include "window/themes/window_theme.h"
#include "lang/lang_keys.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/wrap/slide_wrap.h"
#include "styles/style_layers.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "ui/widgets/box_content_divider.h"
#include "ui/widgets/scroll_area.h"
#include "window/section_memento.h"
#include "window/section_widget.h"
#include "info/info_controller.h"
#include "info/info_layer_widget.h"
#include "info/info_memento.h"
#include "ui/layers/layer_widget.h"
#include <QtGui/QKeyEvent>

#include <QtCore/QDir>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QTemporaryFile>
#include <QtCore/QTimer>
#include <memory>
#include <set>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QStandardPaths>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtSvg/QSvgRenderer>
#include <QtCore/QFileInfo>
#include <QtWidgets/QFileDialog>

#ifdef DELTA_HAS_ZXING
#include <ZXing/ReadBarcode.h>
#include <ZXing/ReaderOptions.h>
#include <ZXing/Barcode.h>
#endif // DELTA_HAS_ZXING
#include <QtGui/QImageReader>
#include <QtCore/QElapsedTimer>
#ifdef DELTA_HAS_QT_MULTIMEDIA
#include <QtMultimedia/QCamera>
#include <QtMultimedia/QMediaDevices>
#include <QtMultimedia/QMediaCaptureSession>
#include <QtMultimedia/QVideoSink>
#include <QtMultimedia/QVideoFrame>
#include "platform/platform_specific.h"
#endif // DELTA_HAS_QT_MULTIMEDIA

#include <algorithm>

namespace Delta {
namespace {

constexpr auto kDefaultAppPickerUrl = "https://webxdc.org/apps/";

[[nodiscard]] QString AppPickerUrlFile() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
		+ u"/deltagram/app_picker_url"_q;
}

} // namespace

namespace {

class ContactListRow final : public PeerListRow {
public:
	explicit ContactListRow(ContactRow contact, bool showAddress = false)
	: PeerListRow(contact.id)
	, data(std::move(contact))
	, _empty(Ui::EmptyUserpic::UserpicColor(Ui::EmptyUserpic::ColorIndex(data.id)), data.name)
	, _photo(data.avatar) {
		if (data.name == data.address) data.name = u"Contact"_q;
		setCustomStatus(showAddress ? data.address : QString());
		setSkipPeerBadge(true);
		for (const auto &word : (data.name + ' ' + data.address).toLower().split(' ', Qt::SkipEmptyParts)) {
			_words.emplace(word);
			_letters.emplace(word.front());
		}
	}
	QString generateName() override { return data.name; }
	QString generateShortName() override { return data.name; }
	const base::flat_set<QChar> &generateNameFirstLetters() const override { return _letters; }
	const base::flat_set<QString> &generateNameWords() const override { return _words; }
	PaintRoundImageCallback generatePaintUserpicCallback(bool) override {
		return [=](QPainter &p, int x, int y, int outerWidth, int size) {
			if (_photo.isNull()) {
				_empty.paintCircle(p, x, y, outerWidth, size);
				return;
			}
			p.save();
			p.setRenderHint(QPainter::Antialiasing);
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			auto clip = QPainterPath();
			clip.addEllipse(QRectF(x, y, size, size));
			p.setClipPath(clip);
			p.drawImage(QRect(x, y, size, size), _photo);
			p.restore();
		};
	}
	ContactRow data;
private:
	Ui::EmptyUserpic _empty;
	QImage _photo;
	base::flat_set<QChar> _letters;
	base::flat_set<QString> _words;
};

void LoadAllContacts(Fn<void(std::vector<ContactRow>, QString)> done) {
	struct State {
		std::vector<ContactRow> contacts;
		QString error;
		int remaining = 2;
		Fn<void(std::vector<ContactRow>, QString)> done;
	};
	const auto state = std::make_shared<State>();
	state->done = std::move(done);
	const auto current = CaptureAccountGuard();
	const auto onPart = [=](std::vector<ContactRow> part, QString error) {
		if (!error.isEmpty() && state->error.isEmpty()) {
			state->error = error;
		}
		for (auto &contact : part) {
			if (contact.id <= 9) {
				continue;
			}
			const auto exists = ranges::any_of(state->contacts, [&](const ContactRow &row) {
				return row.id == contact.id;
			});
			if (!exists) {
				state->contacts.push_back(std::move(contact));
			}
		}
		if (--state->remaining == 0 && state->done) {
			if (current && !current()) {
				return;
			}
			auto cb = std::move(state->done);
			cb(std::move(state->contacts), std::move(state->error));
		}
	};
	ListContacts(onPart, false);
	ListContacts(onPart, true);
}

class ContactListController final : public PeerListController {
public:
	ContactListController(not_null<Main::Session*> session, Fn<void(int)> done,
			bool selectMembers = false, Fn<void(ContactRow)> pick = nullptr,
			std::optional<std::vector<ContactRow>> preloaded = std::nullopt,
			QString preloadError = QString())
	: _selectMembers(selectMembers)
	, _session(session)
	, _done(std::move(done))
	, _pick(std::move(pick))
	, _preloaded(std::move(preloaded))
	, _loadError(std::move(preloadError)) {
		setStyleOverrides(&st::contactsWithStories);
	}
	Main::Session &session() const override { return *_session; }
	bool trackSelectedList() override { return _selectMembers; }
	std::vector<int> selectedMembers() const {
		auto ids = std::vector<int>();
		for (auto i = 0; i != delegate()->peerListFullRowsCount(); ++i) {
			const auto row = delegate()->peerListRowAt(i);
			if (row->checked()) ids.push_back(int(row->id()));
		}
		return ids;
	}
	void showError(QString error) {
		setDescriptionText(error);
		delegate()->peerListRefreshRows();
	}
	bool isForeignRow(PeerListRowId) override { return _selectMembers; }
	bool handleDeselectForeignRow(PeerListRowId id) override {
		if (!_selectMembers) return false;
		if (const auto row = delegate()->peerListFindRow(id)) {
			_selectMembers = false;
			delegate()->peerListSetRowChecked(row, false);
			_selectMembers = true;
		}
		return true;
	}
	void prepare() override {
		delegate()->peerListSetTitle(tr::lng_contacts_header());
		delegate()->peerListSetSearchMode(PeerListSearchMode::Enabled);
		setSearchNoResultsText(tr::lng_blocked_list_not_found(tr::now));
		if (_preloaded) {
			auto contacts = std::move(*_preloaded);
			_preloaded.reset();
			if (!_loadError.isEmpty() && contacts.empty()) {
				setDescriptionText(_loadError);
				delegate()->peerListRefreshRows();
				return;
			}
			for (auto &contact : contacts) {
				if (contact.id > 9 && !delegate()->peerListFindRow(contact.id)) {
					delegate()->peerListAppendRow(std::make_unique<ContactListRow>(std::move(contact), bool(_pick)));
				}
			}
			setDescriptionText(!_loadError.isEmpty() ? _loadError
				: delegate()->peerListFullRowsCount() ? QString() : tr::lng_contacts_not_found(tr::now));
			sort();
			return;
		}
		setDescriptionText(tr::lng_contacts_loading(tr::now));
		const auto guard = std::weak_ptr<int>(_alive);
		const auto receive = [=](std::vector<ContactRow> contacts, QString error) {
			if (guard.expired()) return;
			if (!error.isEmpty()) {
				_loadError = error;
				setDescriptionText(error);
				return;
			}
			for (auto &contact : contacts) {
				if (contact.id > 9 && !delegate()->peerListFindRow(contact.id)) {
					delegate()->peerListAppendRow(std::make_unique<ContactListRow>(std::move(contact), bool(_pick)));
				}
			}
			setDescriptionText(!_loadError.isEmpty() ? _loadError
				: delegate()->peerListFullRowsCount() ? QString() : tr::lng_contacts_not_found(tr::now));
			sort();
		};
		ListContacts(receive);
		ListContacts(receive, true);
	}
	bool toggleSort() { _alphabet = !_alphabet; sort(); return _alphabet; }
	base::unique_qptr<Ui::PopupMenu> rowContextMenu(QWidget *parent, not_null<PeerListRow*> row) override {
		if (_selectMembers || _pick) return nullptr;
		const auto contact = static_cast<ContactListRow*>(row.get())->data;
		auto menu = base::make_unique_q<Ui::PopupMenu>(parent, st::popupMenuWithIcons);
		const auto session = _session;
		const auto guard = std::weak_ptr<int>(_alive);
		menu->addAction(u"Open Chat"_q, [=] {
			if (guard.expired()) return;
			if (const auto found = delegate()->peerListFindRow(contact.id)) rowClicked(found);
		}, &st::menuIconChatBubble);
		menu->addAction(u"Share Contact"_q, [=] {
			const auto holder = std::make_shared<QPointer<PeerListBox>>();
			const auto busy = std::make_shared<bool>(false);
			auto controller = std::make_unique<ChooseRecipientBoxController>(session,
				[=](not_null<Data::Thread*> thread) {
					if (*busy) return;
					*busy = true;
					const auto userId = int(peerToUser(thread->peer()->id).bare);
					ShareContact(contact.id, userId, [=](QString error) {
						*busy = false;
						if (!*holder) return;
						if (!error.isEmpty()) { Ui::show(Ui::MakeInformBox(error)); return; }
						(*holder)->closeBox();
					});
				}, [](not_null<Data::Thread*> thread) { return thread->peer()->isUser(); });
			Ui::show(Box<PeerListBox>(std::move(controller), [=](not_null<PeerListBox*> box) {
				*holder = box.get();
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}), Ui::LayerOption::KeepOther);
		}, &st::menuIconShare);
		menu->addAction(u"Delete Contact"_q, [=] {
			if (guard.expired()) return;
			Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(rpl::single(u"Delete contact"_q));
				box->addRow(object_ptr<Ui::FlatLabel>(box, u"Delete %1 from your contacts?"_q.arg(contact.name), st::aboutLabel), st::boxRowPadding);
				const auto check = box->addRow(object_ptr<Ui::Checkbox>(box,
					u"Also delete chat and its messages"_q, false, st::defaultCheckbox), st::boxRowPadding);
				const auto status = box->addRow(object_ptr<Ui::FlatLabel>(box, QString(), st::aboutLabel), st::boxRowPadding);
				const auto weak = base::make_weak(box);
				const auto busy = std::make_shared<bool>(false);
				box->addButton(tr::lng_box_delete(), [=] {
					if (*busy || guard.expired()) return;
					*busy = true;
					DeleteContact(contact.id, check->checked(), [=](QString error) {
						if (!weak || guard.expired()) return;
						*busy = false;
						if (!error.isEmpty()) { status->setText(error); return; }
						if (const auto found = delegate()->peerListFindRow(contact.id)) delegate()->peerListRemoveRow(found);
						delegate()->peerListRefreshRows();
						box->closeBox();
					});
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}), Ui::LayerOption::KeepOther);
		}, &st::menuIconDelete);
		return menu;
	}
	void rowClicked(not_null<PeerListRow*> row) override {
		if (_pick) {
			if (_busy) return;
			_busy = true;
			auto pick = _pick;
			const auto contact = static_cast<ContactListRow*>(row.get())->data;
			const auto guard = std::weak_ptr<int>(_alive);
			const auto current = CaptureAccountGuard();
			QTimer::singleShot(0, [this, pick = std::move(pick), contact, guard, current] {
				if (guard.expired()) return;
				_busy = false;
				if (current && current()) pick(contact);
			});
			return;
		}
		if (_selectMembers) {
			const auto checked = !row->checked();
			delegate()->peerListSetRowChecked(row, checked);
			return;
		}
		if (_busy) return;
		_busy = true;
		const auto guard = std::weak_ptr<int>(_alive);
		const auto current = CaptureAccountGuard();
		OpenContact(static_cast<ContactListRow*>(row.get())->data, [=](int id, QString error) {
			if (guard.expired() || !current || !current()) return;
			_busy = false;
			if (!error.isEmpty()) { setDescriptionText(error); return; }
			// Closing the list destroys this controller and its callback.
			auto done = _done;
			// The list or profile may disappear between the reply and this tick.
			QTimer::singleShot(0, [done = std::move(done), id, guard, current] {
				if (guard.expired() || !current || !current()) return;
				done(id);
			});
		});
	}
private:
	bool _selectMembers = false;
	void sort() {
		for (auto i = 0; i != delegate()->peerListFullRowsCount(); ++i) {
			const auto row = delegate()->peerListRowAt(i);
			const auto name = static_cast<ContactListRow*>(row.get())->data.name.trimmed();
			row->setSection(!name.isEmpty() && name.front().isLetter()
				? QString(name.front().toUpper()) : u"#"_q);
		}
		delegate()->peerListSetShowSectionHeaders(_alphabet);
		delegate()->peerListSortRows([=](const PeerListRow &a, const PeerListRow &b) {
			const auto &one = static_cast<const ContactListRow&>(a).data;
			const auto &two = static_cast<const ContactListRow&>(b).data;
			if (!_alphabet && one.lastSeen != two.lastSeen) return one.lastSeen > two.lastSeen;
			return one.name.compare(two.name, Qt::CaseInsensitive) < 0;
		});
		delegate()->peerListRefreshRows();
	}
	const not_null<Main::Session*> _session;
	Fn<void(int)> _done;
	Fn<void(ContactRow)> _pick;
	std::optional<std::vector<ContactRow>> _preloaded;
	QString _loadError;
	std::shared_ptr<int> _alive = std::make_shared<int>(0);
	bool _alphabet = false;
	bool _busy = false;
};

class ChannelSubscribersController final : public PeerListController {
public:
	ChannelSubscribersController(not_null<Main::Session*> session, int userId)
	: _session(session), _userId(userId) {
		setStyleOverrides(&st::contactsWithStories);
	}
	Main::Session &session() const override { return *_session; }
	bool trackSelectedList() override { return false; }
	void prepare() override {
		delegate()->peerListSetTitle(rpl::single(u"Subscribers"_q));
		delegate()->peerListSetSearchMode(PeerListSearchMode::Enabled);
		setSearchNoResultsText(tr::lng_blocked_list_not_found(tr::now));
		setDescriptionText(u"Loading…"_q);
		const auto guard = std::weak_ptr<int>(_alive);
		ChannelRequest(_userId, u"get_full_chat_by_id"_q, {}, [=](QJsonValue value, QString error) {
			if (guard.expired()) return;
			const auto chat = value.toObject();
			if (!error.isEmpty() || chat.value(u"chatType"_q).toString() != u"OutBroadcast"_q) {
				setDescriptionText(error.isEmpty() ? u"Only the channel owner can manage subscribers."_q : error);
				return;
			}
			for (const auto id : chat.value(u"contactIds"_q).toArray()) {
				if (id.toInt() > 9) _initial.insert(id.toInt());
			}
			_ready = true;
			const auto receive = [=](std::vector<ContactRow> contacts, QString failure) {
				if (guard.expired()) return;
				if (!failure.isEmpty()) { setDescriptionText(failure); return; }
				for (auto &contact : contacts) {
					if (!_initial.contains(contact.id) || delegate()->peerListFindRow(contact.id)) continue;
					auto row = std::make_unique<ContactListRow>(std::move(contact));
					delegate()->peerListAppendRow(std::move(row));
				}
				setDescriptionText(_initial.empty()
					? u"No subscribers yet. Share your channel invitation to add subscribers."_q
					: u"Only you can see the subscriber list."_q);
				delegate()->peerListRefreshRows();
			};
			ListContacts(receive);
			ListContacts(receive, true);
		});
	}
	void rowClicked(not_null<PeerListRow*> row) override {
		if (!_ready || _busy) return;
		const auto guard = std::weak_ptr<int>(_alive);
		OpenContact(static_cast<ContactListRow*>(row.get())->data, [=](int id, QString error) {
			if (guard.expired()) return;
			if (!error.isEmpty()) { setDescriptionText(error); return; }
			if (const auto window = _session->tryResolveWindow()) {
				QTimer::singleShot(0, crl::guard(window, [=] {
					if (guard.expired()) return;
					window->hideLayer();
					window->showPeerHistory(peerFromUser(UserId(id)));
				}));
			}
		});
	}
	base::unique_qptr<Ui::PopupMenu> rowContextMenu(QWidget *parent, not_null<PeerListRow*> row) override {
		auto menu = base::make_unique_q<Ui::PopupMenu>(parent, st::popupMenuWithIcons);
		const auto contact = static_cast<ContactListRow*>(row.get())->data;
		const auto guard = std::weak_ptr<int>(_alive);
		menu->addAction(u"Remove Subscriber"_q, [=] {
			Ui::show(Ui::MakeConfirmBox({
				.text = u"Remove %1 from this channel?"_q.arg(contact.name),
				.confirmed = [=](Fn<void()> close) {
					close();
					if (guard.expired() || _busy) return;
					_busy = true;
					ChannelRequest(_userId, u"remove_contact_from_chat"_q, { contact.id }, [=](QJsonValue, QString error) {
						if (guard.expired()) return;
						_busy = false;
						if (!error.isEmpty()) { setDescriptionText(error); return; }
						_initial.erase(contact.id);
						if (const auto found = delegate()->peerListFindRow(contact.id)) delegate()->peerListRemoveRow(found);
						delegate()->peerListRefreshRows();
					});
				},
			}), Ui::LayerOption::KeepOther);
		}, &st::menuIconDelete);
		return menu;
	}
private:
	const not_null<Main::Session*> _session;
	const int _userId;
	std::set<int> _initial;
	std::shared_ptr<int> _alive = std::make_shared<int>(0);
	bool _ready = false, _busy = false;
};

} // namespace

void ShowChannelSubscribers(not_null<Main::Session*> session, int userId, Fn<void()> done) {
	if (!OwnsSession(session)) {
		return;
	}
	auto controller = std::make_unique<ChannelSubscribersController>(session, userId);
	Ui::show(Box<PeerListBox>(std::move(controller), [=](not_null<PeerListBox*> box) {
		const auto weak = QPointer<PeerListBox>(box.get());
		const auto finish = [=] {
			if (weak) weak->closeBox();
			if (done) done();
		};
		box->addButton(tr::lng_close(), finish);
		box->addLeftButton(rpl::single(u"Add Subscribers"_q), [=] { ShowChannelInvite(session, userId); });
	}), Ui::LayerOption::KeepOther);
}

namespace {

class ChannelActionButton final : public Ui::RippleButton {
public:
	ChannelActionButton(QWidget *parent, QString text, const style::icon &icon)
	: Ui::RippleButton(parent, st::defaultRippleAnimation)
	, _text(std::move(text))
	, _icon(&icon) {
		show();
	}
	void setContent(QString text, const style::icon &icon) {
		_text = std::move(text);
		_icon = &icon;
		update();
	}
	QString accessibilityName() override { return _text; }
protected:
	void paintEvent(QPaintEvent *e) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(rect(), 8, 8);
		paintRipple(p, 0, 0);
		_icon->paint(p, (width() - _icon->width()) / 2, 6, width());
		p.setFont(st::infoProfileTopBarActionButtonFont);
		p.setPen(st::windowFg);
		p.drawText(QRect(0, 32, width(), 20), Qt::AlignCenter, _text);
	}
private:
	QString _text;
	const style::icon *_icon;
};

void FillChannelInfo(
		not_null<Ui::VerticalLayout*> box,
		not_null<Window::SessionController*> controller,
		int userId,
		Fn<void()> close) {
	const auto session = &controller->session();
	const auto status = box->add(object_ptr<Ui::FlatLabel>(box, u"Loading…"_q, st::aboutLabel), st::boxRowPadding);
	const auto weak = QPointer<Ui::VerticalLayout>(box.get());
	const auto current = CaptureAccountGuard();
	if (!OwnsSession(session) || !current) {
		status->setText(u"This channel cannot be opened."_q);
		return;
	}
	ChannelRequest(userId, u"get_full_chat_by_id"_q, {}, [=](QJsonValue value, QString error) {
		if (!weak || !OwnsSession(session) || !current || !current()) return;
		if (!error.isEmpty()) { status->setText(error); return; }
		const auto info = value.toObject();
		const auto nameValue = box->lifetime().make_state<QString>(info.value(u"name"_q).toString());
		const auto descriptionValue = box->lifetime().make_state<QString>();
		const auto owner = info.value(u"chatType"_q).toString() == u"OutBroadcast"_q;
		status->setText(QString());
		const auto header = box->add(object_ptr<Ui::FixedHeightWidget>(box, 190), style::margins());
		const auto peer = session->data().peer(peerFromUser(UserId(userId)));
		const auto photo = Ui::CreateChild<Ui::UserpicButton>(header, peer, st::infoProfileCover.photo);
		const auto photoPath = box->lifetime().make_state<QString>(info.value(u"profileImage"_q).toString());
		photo->setClickedCallback([=] {
			auto reader = QImageReader(*photoPath);
			reader.setAutoTransform(true);
			const auto image = reader.read();
			if (image.isNull()) return;
			const auto id = peer->userpicPhotoId();
			const auto fullPhoto = session->data().photo(
				(id && id != PeerData::kUnknownPhotoId)
					? id
					: PhotoId(0x7000000000000000ULL | uint64(userId)));
			const auto ready = Images::FromImageInMemory(image, "JPG");
			fullPhoto->updateImages({}, ready, ready, ready, {}, {}, 0);
			controller->openPhoto(fullPhoto, peer);
		});
		const auto nameStyle = header->lifetime().make_state<style::FlatLabel>(st::infoProfileCover.name);
		nameStyle->align = style::al_center;
		const auto statusStyle = header->lifetime().make_state<style::FlatLabel>(st::infoProfileCover.status);
		statusStyle->align = style::al_center;
		const auto name = Ui::CreateChild<Ui::FlatLabel>(header, *nameValue, *nameStyle);
		const auto role = Ui::CreateChild<Ui::FlatLabel>(header, ChannelStatusValue(userId), *statusStyle);
		photo->show();
		name->show();
		role->show();
		header->widthValue() | rpl::on_next([=](int width) {
			photo->moveToLeft((width - photo->width()) / 2, 18);
			name->resizeToWidth(std::max(0, width - 40));
			role->resizeToWidth(std::max(0, width - 40));
			name->moveToLeft(20, 112);
			role->moveToLeft(20, 140);
		}, header->lifetime());
		const auto actions = box->add(object_ptr<Ui::FixedHeightWidget>(box, 76), style::margins());
		const auto buttons = actions->lifetime().make_state<std::vector<ChannelActionButton*>>();
		const auto layoutActions = [=] {
			if (buttons->empty()) return;
			const auto gap = 8;
			const auto available = std::max(0, actions->width() - 36);
			const auto width = std::max(0, (available - gap * (int(buttons->size()) - 1)) / int(buttons->size()));
			for (auto i = 0; i != int(buttons->size()); ++i) {
				(*buttons)[i]->setGeometry(18 + i * (width + gap), 0, width, 56);
			}
		};
		actions->widthValue() | rpl::on_next([=] { layoutActions(); }, actions->lifetime());
		const auto addQuickAction = [=](QString text, const style::icon &icon, Fn<void()> action, bool first = false) {
			const auto button = Ui::CreateChild<ChannelActionButton>(actions, std::move(text), icon);
			button->setClickedCallback(std::move(action));
			if (first) buttons->insert(buttons->begin(), button); else buttons->push_back(button);
			layoutActions();
			return button;
		};
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		const auto about = box->add(object_ptr<Ui::FlatLabel>(box, QString(), st::aboutLabel), style::margins(23, 18, 23, 4));
		about->setSelectable(true);
		box->add(object_ptr<Ui::FlatLabel>(box, u"Description"_q, st::infoProfileStatus), style::margins(23, 0, 23, 18));
		const auto view = Settings::AddButtonWithIcon(box, rpl::single(u"VIEW CHANNEL"_q), st::infoMainButton);
		view->setClickedCallback([=] { controller->showPeerHistory(peer->id); });
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		ChannelRequest(userId, u"get_chat_description"_q, {}, [=](QJsonValue text, QString failure) {
			if (weak) {
				*descriptionValue = text.toString();
				if (failure.isEmpty()) {
					about->setMarkedText(TextUtilities::ParseEntities(*descriptionValue, TextParseLinks));
				} else {
					about->setText(failure);
				}
			}
		});
		for (const auto &[type, label, icon] : std::vector<std::tuple<QString, QString, const style::icon*>>{
			{ u"Image"_q, u"Photos"_q, &st::infoIconMediaPhoto },
			{ u"Video"_q, u"Videos"_q, &st::infoIconMediaVideo },
			{ u"File"_q, u"Files"_q, &st::infoIconMediaFile },
			{ u"Gif"_q, u"GIFs"_q, &st::infoIconMediaGif },
		}) {
			const auto ids = box->lifetime().make_state<QJsonArray>();
			const auto text = box->lifetime().make_state<rpl::variable<QString>>(label);
			const auto wrap = box->add(object_ptr<Ui::SlideWrap<Ui::SettingsButton>>(box,
				Settings::CreateButtonWithIcon(box, text->value(), st::infoSharedMediaButton,
					{ .icon = icon, .type = Settings::IconType::Simple })), style::margins());
			const auto button = wrap->entity();
			wrap->toggle(false, anim::type::instant);
			ChannelRequest(userId, u"get_chat_media"_q, { type, QJsonValue(), QJsonValue() },
				[=](QJsonValue value, QString failure) {
					if (!weak || !failure.isEmpty()) return;
					*ids = value.toArray();
					const auto count = int(ids->size());
					*text = (type == u"Image"_q) ? tr::lng_profile_photos(tr::now, lt_count, count)
						: (type == u"Video"_q) ? tr::lng_profile_videos(tr::now, lt_count, count)
						: (type == u"File"_q) ? tr::lng_profile_files(tr::now, lt_count, count)
						: tr::lng_profile_gifs(tr::now, lt_count, count);
					wrap->toggle(!ids->empty(), anim::type::instant);
				});
			button->setClickedCallback([=] {
				Ui::show(Box([=](not_null<Ui::GenericBox*> media) {
					media->setTitle(rpl::single(label));
					media->addRow(object_ptr<Ui::FlatLabel>(media, u"Select an item to view its message."_q, st::aboutLabel), st::boxRowPadding);
					for (auto i = ids->size(); i > std::max(0, int(ids->size()) - 100); --i) {
						const auto messageId = (*ids)[i - 1].toInt();
						const auto item = media->addRow(object_ptr<Ui::SettingsButton>(media,
							rpl::single(u"%1 %2"_q.arg(label).arg(i)), st::settingsButtonNoIcon), style::margins());
						item->setClickedCallback([=] {
							media->closeBox();
							controller->showPeerHistory(peer->id, Window::SectionShow(), MsgId(messageId));
						});
					}
					media->addButton(tr::lng_close(), [=] { media->closeBox(); });
				}), Ui::LayerOption::KeepOther);
			});
		}
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		const auto menuActions = box->lifetime().make_state<std::vector<std::pair<QString, Fn<void()>>>>();
		const auto popup = box->lifetime().make_state<std::unique_ptr<Ui::PopupMenu>>();
		const auto addAction = [=](QString text, Fn<void()> action) {
			menuActions->emplace_back(text, action);
			const auto icon = (text == u"Subscribers"_q) ? &st::menuIconGroups
				: (text == u"Change channel photo"_q) ? &st::menuIconPhotoSet
				: (text == u"Leave channel"_q) ? &st::menuIconLeave : &st::menuIconEdit;
			if (text == u"Edit channel"_q) {
				addQuickAction(u"Edit"_q, *icon, std::move(action));
			} else {
				const auto button = Settings::AddButtonWithIcon(box, rpl::single(text), st::infoProfileButton, { .icon = icon, .type = Settings::IconType::Simple });
				button->setClickedCallback(std::move(action));
			}
		};
		if (owner) {
			addQuickAction(u"Invite"_q, st::menuIconInvite, [=] { ShowChannelInvite(session, userId); });
			addAction(u"Subscribers"_q, [=] { ShowChannelSubscribers(session, userId, [=] {
				if (weak) ChannelRequest(userId, u"get_full_chat_by_id"_q, {}, [=](QJsonValue, QString) {
					if (weak) role->setText(StatusSubtitle(userId).value_or(QString()));
				});
			}); });
			addAction(u"Edit channel"_q, [=] {
				Ui::show(Box([=](not_null<Ui::GenericBox*> edit) {
					edit->setTitle(rpl::single(u"Edit Channel"_q));
					const auto title = edit->addRow(object_ptr<Ui::InputField>(edit, st::defaultInputField, rpl::single(u"Channel name"_q), *nameValue));
					const auto description = edit->addRow(object_ptr<Ui::InputField>(edit, st::newGroupDescription, Ui::InputField::Mode::MultiLine, rpl::single(u"Description"_q), *descriptionValue));
					const auto busy = edit->lifetime().make_state<bool>(false);
					const auto editWeak = QPointer<Ui::GenericBox>(edit.get());
					edit->addButton(tr::lng_settings_save(), [=] {
						if (*busy) return;
						const auto text = title->getLastText().trimmed();
						if (text.isEmpty()) { title->showError(); return; }
						*busy = true;
						ChannelRequest(userId, u"set_chat_name"_q, { text }, [=](QJsonValue, QString failure) {
							if (!editWeak) return;
							if (!failure.isEmpty()) { *busy = false; Ui::show(Ui::MakeInformBox(failure)); return; }
							const auto desc = description->getLastText();
							ChannelRequest(userId, u"set_chat_description"_q, { desc }, [=](QJsonValue, QString failure) {
								if (!editWeak) return;
								*busy = false;
								if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
								if (weak) { *nameValue = text; *descriptionValue = desc; name->setText(text); about->setMarkedText(TextUtilities::ParseEntities(desc, TextParseLinks)); }
								edit->closeBox();
							});
						});
					});
					edit->addButton(tr::lng_cancel(), [=] { edit->closeBox(); });
				}), Ui::LayerOption::KeepOther);
			});
			addAction(u"Change channel photo"_q, [=] {
				FileDialog::GetOpenPath(
					box.get(),
					u"Channel photo"_q,
					u"Images (*.png *.jpg *.jpeg *.webp)"_q,
					[=](FileDialog::OpenResult &&result) {
						if (!weak || !current || !current() || result.paths.isEmpty()) return;
						const auto path = result.paths.front();
						ChannelRequest(userId, u"set_chat_profile_image"_q, { path }, [=](QJsonValue, QString failure) {
							if (!weak || !current || !current()) return;
							if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
							*photoPath = path;
							photo->showCustom(QImage(path));
						});
					});
			});
		}
		addQuickAction(u"More"_q, st::infoTopBarMenu.icon, [=] {
			*popup = std::make_unique<Ui::PopupMenu>(actions, st::popupMenuWithIcons);
			(*popup)->deleteOnHide(false);
			for (const auto &[text, action] : *menuActions) {
				(*popup)->addAction(text, action);
			}
			(*popup)->setForcedOrigin(Ui::PanelAnimation::Origin::TopRight);
			(*popup)->popup(Ui::PopupMenu::ConstrainToParentScreen(
				popup->get(), actions->mapToGlobal(QPoint(actions->width() - 18, 56))));
		});
		const auto muted = box->lifetime().make_state<bool>(info.value(u"isMuted"_q).toBool());
		const auto busy = box->lifetime().make_state<bool>(false);
		const auto mute = addQuickAction(*muted ? u"Unmute"_q : u"Mute"_q,
			*muted ? st::menuIconUnmute : st::menuIconMute, nullptr, true);
		mute->setClickedCallback([=] {
			if (*busy) return;
			*busy = true;
			ChannelRequest(userId, u"set_chat_mute_duration"_q, { QJsonObject{ { u"kind"_q, *muted ? u"NotMuted"_q : u"Forever"_q } } }, [=](QJsonValue, QString failure) {
				if (!weak) return;
				*busy = false;
				if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
				*muted = !*muted;
				mute->setContent(*muted ? u"Unmute"_q : u"Mute"_q,
					*muted ? st::menuIconUnmute : st::menuIconMute);
			});
		});
		if (!owner && info.value(u"contactIds"_q).toArray().contains(1)) {
			addAction(u"Leave channel"_q, [=] {
				Ui::show(Ui::MakeConfirmBox({
					.text = u"Leave this channel?"_q,
					.confirmed = [=](Fn<void()> closeConfirm) {
						closeConfirm();
						if (!weak || !current || !current()) return;
						ChannelRequest(userId, u"remove_contact_from_chat"_q, { 1 }, [=](QJsonValue, QString error) {
							if (!weak || !current || !current()) return;
							if (!error.isEmpty()) { Ui::show(Ui::MakeInformBox(error)); return; }
							if (close) close();
						});
					},
				}), Ui::LayerOption::KeepOther);
			});
		}
	});
}

void FillGroupInfo(
		not_null<Ui::VerticalLayout*> box,
		not_null<Window::SessionController*> controller,
		int userId,
		Fn<void()> close) {
	const auto session = &controller->session();
	const auto status = box->add(object_ptr<Ui::FlatLabel>(box, u"Loading…"_q, st::aboutLabel), st::boxRowPadding);
	const auto weak = QPointer<Ui::VerticalLayout>(box.get());
	const auto current = CaptureAccountGuard();
	if (!OwnsSession(session)
		|| !current
		|| userId <= 9
		|| !CoreGroupChatId(userId)) {
		status->setText(kGroupInfoUnavailable);
		return;
	}
	ChannelRequest(userId, u"get_full_chat_by_id"_q, {}, [=](QJsonValue value, QString error) {
		if (!weak || !OwnsSession(session) || !current || !current()) return;
		if (!error.isEmpty()) { status->setText(error); return; }
		const auto parsed = CoreGroupChatFromJson(value.toObject(), uint64(userId));
		if (parsed.kind == CoreGroupRead::NotGroup) {
			status->setText(kGroupInfoNotGroup);
			return;
		}
		if (parsed.kind != CoreGroupRead::Group) {
			status->setText(kGroupInfoUnreadable);
			return;
		}
		const auto rawInfo = value.toObject();
		const auto group = parsed.group;
		const auto canSend = rawInfo.value(u"canSend"_q).toBool(true);
		const auto isEncrypted = rawInfo.value(u"isEncrypted"_q).toBool(true);
		const auto selfInGroup = rawInfo.value(u"selfInGroup"_q).toBool(
			CoreGroupMemberInChat(group, 1));
		status->setText(QString());
		const auto nameValue = box->lifetime().make_state<QString>(group.name);
		const auto descriptionValue = box->lifetime().make_state<QString>();
		const auto header = box->add(object_ptr<Ui::FixedHeightWidget>(box, 190), style::margins());
		const auto peer = session->data().peer(peerFromUser(UserId(userId)));
		const auto photo = Ui::CreateChild<Ui::UserpicButton>(header, peer, st::infoProfileCover.photo);
		const auto photoPath = box->lifetime().make_state<QString>(group.profileImage);
		photo->setClickedCallback([=] {
			auto reader = QImageReader(*photoPath);
			reader.setAutoTransform(true);
			const auto image = reader.read();
			if (image.isNull()) return;
			const auto id = peer->userpicPhotoId();
			const auto fullPhoto = session->data().photo(
				(id && id != PeerData::kUnknownPhotoId)
					? id
					: PhotoId(0x7000000000000000ULL | uint64(userId)));
			const auto ready = Images::FromImageInMemory(image, "JPG");
			fullPhoto->updateImages({}, ready, ready, ready, {}, {}, 0);
			controller->openPhoto(fullPhoto, peer);
		});
		const auto nameStyle = header->lifetime().make_state<style::FlatLabel>(st::infoProfileCover.name);
		nameStyle->align = style::al_center;
		const auto statusStyle = header->lifetime().make_state<style::FlatLabel>(st::infoProfileCover.status);
		statusStyle->align = style::al_center;
		const auto memberCount = int(group.contactIds.size());
		const auto roleText = (memberCount == 1)
			? u"1 member"_q
			: u"%1 members"_q.arg(memberCount);
		const auto name = Ui::CreateChild<Ui::FlatLabel>(header, nameValue->isEmpty() ? u"Group"_q : *nameValue, *nameStyle);
		const auto role = Ui::CreateChild<Ui::FlatLabel>(header, roleText, *statusStyle);
		photo->show();
		name->show();
		role->show();
		header->widthValue() | rpl::on_next([=](int width) {
			photo->moveToLeft((width - photo->width()) / 2, 18);
			name->resizeToWidth(std::max(0, width - 40));
			role->resizeToWidth(std::max(0, width - 40));
			name->moveToLeft(20, 112);
			role->moveToLeft(20, 140);
		}, header->lifetime());
		const auto actions = box->add(object_ptr<Ui::FixedHeightWidget>(box, 76), style::margins());
		const auto buttons = actions->lifetime().make_state<std::vector<ChannelActionButton*>>();
		const auto layoutActions = [=] {
			if (buttons->empty()) return;
			const auto gap = 8;
			const auto available = std::max(0, actions->width() - 36);
			const auto width = std::max(0, (available - gap * (int(buttons->size()) - 1)) / int(buttons->size()));
			for (auto i = 0; i != int(buttons->size()); ++i) {
				(*buttons)[i]->setGeometry(18 + i * (width + gap), 0, width, 56);
			}
		};
		actions->widthValue() | rpl::on_next([=] { layoutActions(); }, actions->lifetime());
		const auto addQuickAction = [=](QString text, const style::icon &icon, Fn<void()> action, bool first = false) {
			const auto button = Ui::CreateChild<ChannelActionButton>(actions, std::move(text), icon);
			button->setClickedCallback(std::move(action));
			if (first) buttons->insert(buttons->begin(), button); else buttons->push_back(button);
			layoutActions();
			return button;
		};
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		const auto about = box->add(object_ptr<Ui::FlatLabel>(box, QString(), st::aboutLabel), style::margins(23, 18, 23, 4));
		about->setSelectable(true);
		box->add(object_ptr<Ui::FlatLabel>(box, u"Description"_q, st::infoProfileStatus), style::margins(23, 0, 23, 18));
		const auto view = Settings::AddButtonWithIcon(box, rpl::single(u"VIEW GROUP"_q), st::infoMainButton);
		view->setClickedCallback([=] { controller->showPeerHistory(peer->id); });
		const auto encryption = Settings::AddButtonWithIcon(
			box, rpl::single(u"Encryption info"_q), st::infoProfileButton);
		encryption->setClickedCallback([=] {
			if (!weak || !current || !current()) return;
			ShowCoreChatEncryptionInfo(controller, userId);
		});
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		ChannelRequest(userId, u"get_chat_description"_q, {}, [=](QJsonValue text, QString failure) {
			if (!weak || !current || !current()) return;
			*descriptionValue = text.toString();
			if (failure.isEmpty()) {
				about->setMarkedText(TextUtilities::ParseEntities(*descriptionValue, TextParseLinks));
			} else {
				about->setText(failure);
			}
		});
		if (group.muted.has_value()) {
			const auto muted = box->lifetime().make_state<bool>(*group.muted);
			const auto busy = box->lifetime().make_state<bool>(false);
			const auto mute = addQuickAction(*muted ? u"Unmute"_q : u"Mute"_q,
				*muted ? st::menuIconUnmute : st::menuIconMute, nullptr, true);
			mute->setClickedCallback([=] {
				if (*busy) return;
				*busy = true;
				ChannelRequest(userId, u"set_chat_mute_duration"_q, { QJsonObject{ { u"kind"_q, *muted ? u"NotMuted"_q : u"Forever"_q } } }, [=](QJsonValue, QString failure) {
					if (!weak || !current || !current()) return;
					*busy = false;
					if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
					*muted = !*muted;
					mute->setContent(*muted ? u"Unmute"_q : u"Mute"_q,
						*muted ? st::menuIconUnmute : st::menuIconMute);
				});
			});
		}
		if (selfInGroup && isEncrypted) {
			addQuickAction(u"Invite"_q, st::menuIconInvite, [=] {
				ShowChannelInvite(session, userId);
			});
		}
		if (canSend && selfInGroup) {
			addQuickAction(u"Edit"_q, st::menuIconEdit, [=] {
				Ui::show(Box([=](not_null<Ui::GenericBox*> edit) {
					edit->setTitle(rpl::single(u"Edit Group"_q));
					const auto title = edit->addRow(object_ptr<Ui::InputField>(edit, st::defaultInputField, rpl::single(u"Group name"_q), *nameValue));
					const auto description = edit->addRow(object_ptr<Ui::InputField>(edit, st::newGroupDescription, Ui::InputField::Mode::MultiLine, rpl::single(u"Description"_q), *descriptionValue));
					const auto busy = edit->lifetime().make_state<bool>(false);
					const auto editWeak = QPointer<Ui::GenericBox>(edit.get());
					edit->addButton(tr::lng_settings_save(), [=] {
						if (*busy) return;
						const auto text = title->getLastText().trimmed();
						if (text.isEmpty()) { title->showError(); return; }
						*busy = true;
						ChannelRequest(userId, u"set_chat_name"_q, { text }, [=](QJsonValue, QString failure) {
							if (!editWeak || !current || !current()) return;
							if (!failure.isEmpty()) { *busy = false; Ui::show(Ui::MakeInformBox(failure)); return; }
							const auto desc = description->getLastText();
							ChannelRequest(userId, u"set_chat_description"_q, { desc }, [=](QJsonValue, QString failure) {
								if (!editWeak || !current || !current()) return;
								*busy = false;
								if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
								if (weak) {
									*nameValue = text;
									*descriptionValue = desc;
									name->setText(text);
									about->setMarkedText(TextUtilities::ParseEntities(desc, TextParseLinks));
								}
								edit->closeBox();
							});
						});
					});
					edit->addButton(tr::lng_cancel(), [=] { edit->closeBox(); });
				}), Ui::LayerOption::KeepOther);
			});
		}
		addQuickAction(u"View"_q, st::menuIconChatBubble, [=] {
			controller->showPeerHistory(peer->id);
		});
		if (canSend && selfInGroup && isEncrypted) {
			const auto changePhoto = Settings::AddButtonWithIcon(
				box, rpl::single(u"Change group photo"_q), st::infoProfileButton,
				{ .icon = &st::menuIconPhotoSet, .type = Settings::IconType::Simple });
			changePhoto->setClickedCallback([=] {
				FileDialog::GetOpenPath(
					box.get(),
					u"Group photo"_q,
					u"Images (*.png *.jpg *.jpeg *.webp)"_q,
					[=](FileDialog::OpenResult &&result) {
						if (!weak || !current || !current() || result.paths.isEmpty()) return;
						const auto path = result.paths.front();
						ChannelRequest(userId, u"set_chat_profile_image"_q, { path }, [=](QJsonValue, QString failure) {
							if (!weak || !current || !current()) return;
							if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
							*photoPath = path;
							photo->showCustom(QImage(path));
						});
					});
			});
			const auto addMembers = Settings::AddButtonWithIcon(
				box, rpl::single(u"Add members"_q), st::infoProfileButton,
				{ .icon = &st::menuIconInvite, .type = Settings::IconType::Simple });
			addMembers->setClickedCallback([=] {
				ChooseGroupMembers(session, [=](std::vector<int> ids, Fn<void(QString)> finished) {
					if (!weak || !current || !current()) {
						finished(u"Group window closed."_q);
						return;
					}
					auto filtered = std::vector<int>();
					for (const auto cid : ids) {
						if (cid > 1 && !CoreGroupMemberInChat(group, cid)) {
							filtered.push_back(cid);
						}
					}
					if (filtered.empty()) {
						finished(QString());
						return;
					}
					const auto remaining = std::make_shared<int>(int(filtered.size()));
					const auto firstError = std::make_shared<QString>();
					for (const auto cid : filtered) {
						ChannelRequest(userId, u"add_contact_to_chat"_q, { cid }, [=](QJsonValue, QString failure) {
							if (!failure.isEmpty() && firstError->isEmpty()) {
								*firstError = failure;
							}
							if (--(*remaining) == 0) {
								finished(*firstError);
								if (firstError->isEmpty() && weak && current && current()) {
									if (close) close();
									QTimer::singleShot(0, crl::guard(controller, [=] {
										ShowGroupInfo(controller, userId, Window::SectionShow());
									}));
								}
							}
						});
					}
				});
			});
		}
		if (selfInGroup) {
			const auto leave = Settings::AddButtonWithIcon(
				box, rpl::single(u"Leave group"_q), st::infoProfileButton,
				{ .icon = &st::menuIconLeave, .type = Settings::IconType::Simple });
			leave->setClickedCallback([=] {
				Ui::show(Ui::MakeConfirmBox({
					.text = u"Leave this group?"_q,
					.confirmed = [=](Fn<void()> closeConfirm) {
						closeConfirm();
						if (!weak || !current || !current()) return;
						ChannelRequest(userId, u"remove_contact_from_chat"_q, { 1 }, [=](QJsonValue, QString failure) {
							if (!weak || !current || !current()) return;
							if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
							if (close) close();
						});
					},
				}), Ui::LayerOption::KeepOther);
			});
		}
		box->add(object_ptr<Ui::BoxContentDivider>(box), style::margins());
		box->add(object_ptr<Ui::FlatLabel>(box, u"Members"_q, st::infoProfileStatus), style::margins(23, 18, 23, 8));
		if (group.contactIds.empty()) {
			box->add(object_ptr<Ui::FlatLabel>(box, u"No members."_q, st::aboutLabel), st::boxRowPadding);
		}
		class GroupMemberRow final : public Ui::RippleButton {
		public:
			GroupMemberRow(QWidget *parent, int contactId, QString name, QString subtitle)
			: Ui::RippleButton(parent, st::defaultRippleAnimation)
			, _contactId(contactId)
			, _name(std::move(name))
			, _subtitle(std::move(subtitle))
			, _empty(std::make_unique<Ui::EmptyUserpic>(
				Ui::EmptyUserpic::UserpicColor(Ui::EmptyUserpic::ColorIndex(contactId)),
				_name)) {
				setCursor(style::cur_pointer);
				resize(width(), 54);
			}
			void setMember(QString name, QString subtitle, const QString &avatarPath) {
				if (!name.isEmpty()) {
					_name = std::move(name);
					_empty = std::make_unique<Ui::EmptyUserpic>(
						Ui::EmptyUserpic::UserpicColor(Ui::EmptyUserpic::ColorIndex(_contactId)),
						_name);
				}
				_subtitle = std::move(subtitle);
				if (!avatarPath.isEmpty() && QFileInfo::exists(avatarPath)) {
					_photo = QImage(avatarPath);
				} else {
					_photo = QImage();
				}
				update();
			}
			[[nodiscard]] QString name() const { return _name; }
			void setContextMenuCallback(Fn<void(QPoint)> callback) {
				_contextMenu = std::move(callback);
			}
			void showPopupMenu(base::unique_qptr<Ui::PopupMenu> menu, QPoint globalPos) {
				_menu = std::move(menu);
				if (_menu) {
					_menu->popup(globalPos);
				}
			}

		protected:
			void contextMenuEvent(QContextMenuEvent *e) override {
				if (_contextMenu) {
					e->accept();
					_contextMenu(e->globalPos());
					return;
				}
				Ui::RippleButton::contextMenuEvent(e);
			}

			void paintEvent(QPaintEvent *e) override {
				QPainter p(this);
				const auto over = isOver() || isDown();
				p.fillRect(e->rect(), over ? st::windowBgOver : st::windowBg);
				paintRipple(p, 0, 0);

				constexpr auto kAvatarLeft = 22;
				constexpr auto kAvatarSize = 42;
				constexpr auto kAvatarGap = 14;
				const auto avatarTop = (height() - kAvatarSize) / 2;

				if (_photo.isNull()) {
					_empty->paintCircle(p, kAvatarLeft, avatarTop, width(), kAvatarSize);
				} else {
					p.save();
					p.setRenderHint(QPainter::Antialiasing);
					p.setRenderHint(QPainter::SmoothPixmapTransform);
					QPainterPath clip;
					clip.addEllipse(QRectF(kAvatarLeft, avatarTop, kAvatarSize, kAvatarSize));
					p.setClipPath(clip);
					p.drawImage(QRect(kAvatarLeft, avatarTop, kAvatarSize, kAvatarSize), _photo);
					p.restore();
				}

				const auto textLeft = kAvatarLeft + kAvatarSize + kAvatarGap;
				const auto textWidth = std::max(0, width() - textLeft - 20);
				p.setFont(st::semiboldFont);
				p.setPen(st::windowFg);
				const auto nameElided = st::semiboldFont->elided(_name, textWidth);
				if (_subtitle.isEmpty()) {
					p.drawText(
						QRect(textLeft, 0, textWidth, height()),
						Qt::AlignVCenter | Qt::AlignLeft,
						nameElided);
				} else {
					const auto nameH = st::semiboldFont->height;
					const auto subH = st::normalFont->height;
					const auto top = (height() - nameH - subH - 2) / 2;
					p.drawText(
						QRect(textLeft, top, textWidth, nameH),
						Qt::AlignVCenter | Qt::AlignLeft,
						nameElided);
					p.setFont(st::normalFont);
					p.setPen(st::windowSubTextFg);
					p.drawText(
						QRect(textLeft, top + nameH + 2, textWidth, subH),
						Qt::AlignVCenter | Qt::AlignLeft,
						st::normalFont->elided(_subtitle, textWidth));
				}
			}

		private:
			int _contactId = 0;
			QString _name;
			QString _subtitle;
			std::unique_ptr<Ui::EmptyUserpic> _empty;
			QImage _photo;
			Fn<void(QPoint)> _contextMenu;
			base::unique_qptr<Ui::PopupMenu> _menu;
		};
		for (const auto contactId : group.contactIds) {
			const auto kind = CoreGroupClassifyMember(contactId);
			const auto initialSubtitle = (kind == CoreGroupMemberKind::Self)
				? u"You"_q
				: QString();
			const auto button = box->add(
				object_ptr<GroupMemberRow>(
					box,
					contactId,
					CoreGroupMemberPlaceholder(contactId),
					initialSubtitle));
			const auto weakRow = base::make_weak(button);
			if (kind == CoreGroupMemberKind::Peer
				|| kind == CoreGroupMemberKind::Self
				|| kind == CoreGroupMemberKind::Reserved) {
				AccountRequest(u"get_contact"_q, { contactId }, [=](QJsonValue value, QString failure) {
					if (!weak || !weakRow || !current || !current() || !failure.isEmpty()) return;
					const auto obj = value.toObject();
					const auto parsed = CoreGroupMemberFromContact(
						QJsonObject{ { u"result"_q, value } },
						contactId);
					const auto avatar = obj.value(u"profileImage"_q).toString();
					const auto status = obj.value(u"status"_q).toString().trimmed();
					const auto subtitle = (kind == CoreGroupMemberKind::Self)
						? (status.isEmpty() ? u"You"_q : status)
						: status;
					weakRow->setMember(
						(parsed && !parsed->name.isEmpty()) ? parsed->name : QString(),
						subtitle,
						avatar);
				});
			}
			const auto openProfile = [=] {
				InspectGroupMember(userId, contactId, [=](ContactRow contact, uint64 profileUserId, QString failure) {
					if (!weak || !current || !current()) return;
					if (!failure.isEmpty()) {
						Ui::show(Ui::MakeInformBox(failure));
						return;
					}
					if (CoreGroupClassifyMember(contact.id) == CoreGroupMemberKind::Self
						|| !profileUserId) {
						PushProfileReturn(crl::guard(controller, [=] {
							ShowGroupInfo(controller, userId, Window::SectionShow());
						}));
						controller->showPeerInfo(session->user());
						return;
					}
					if (!RegisterContactForProfile(contact)) {
						Ui::show(Ui::MakeInformBox(kGroupMemberUnreadable));
						return;
					}
					PushProfileReturn(crl::guard(controller, [=] {
						ShowGroupInfo(controller, userId, Window::SectionShow());
					}));
					controller->showPeerInfo(session->data().user(UserId(profileUserId)));
				});
			};
			button->setClickedCallback(openProfile);
			button->setContextMenuCallback([=](QPoint globalPos) {
				if (!weak || !weakRow || !current || !current()) return;
				auto menu = base::make_unique_q<Ui::PopupMenu>(
					button,
					st::popupMenuWithIcons);
				menu->addAction(u"View profile"_q, openProfile, &st::menuIconProfile);
				if (kind == CoreGroupMemberKind::Peer) {
					menu->addAction(u"Send message"_q, [=] {
						AccountRequest(u"create_chat_by_contact_id"_q, { contactId }, [=](QJsonValue value, QString failure) {
							if (!weak || !current || !current()) return;
							if (!failure.isEmpty()) {
								Ui::show(Ui::MakeInformBox(failure));
								return;
							}
							const auto chatId = value.toInt();
							if (chatId > 0) {
								if (close) close();
								QTimer::singleShot(0, crl::guard(controller, [=] {
									controller->showPeerHistory(peerFromUser(UserId(chatId)));
								}));
							}
						});
					}, &st::menuIconChatBubble);
				}
				if (canSend && selfInGroup && kind == CoreGroupMemberKind::Peer) {
					menu->addAction(u"Remove from group"_q, [=] {
						Ui::show(Ui::MakeConfirmBox({
							.text = u"Remove %1 from this group?"_q.arg(weakRow ? weakRow->name() : u"this member"_q),
							.confirmed = [=](Fn<void()> closeConfirm) {
								closeConfirm();
								if (!weak || !current || !current()) return;
								ChannelRequest(userId, u"remove_contact_from_chat"_q, { contactId }, [=](QJsonValue, QString failure) {
									if (!weak || !current || !current()) return;
									if (!failure.isEmpty()) { Ui::show(Ui::MakeInformBox(failure)); return; }
									if (close) close();
									QTimer::singleShot(0, crl::guard(controller, [=] {
										ShowGroupInfo(controller, userId, Window::SectionShow());
									}));
								});
							},
						}), Ui::LayerOption::KeepOther);
					}, &st::menuIconDelete);
				}
				weakRow->showPopupMenu(std::move(menu), globalPos);
			});
		}
	});
}

class ChannelInfoMemento;

class ChannelInfoSection final : public Window::SectionWidget {
public:
	ChannelInfoSection(QWidget *parent, not_null<Window::SessionController*> controller, int userId, Fn<void()> close = nullptr, Window::Column column = Window::Column::Second)
	: Window::SectionWidget(parent, controller)
	, _userId(userId)
	, _inLayer(bool(close))
	, _column(column)
	, _close(close ? std::move(close) : Fn<void()>([=] { controller->showBackFromStack(); }))
	, _scroll(this, st::defaultScrollArea) {
		const auto closeBtn = _inLayer
			? Ui::CreateChild<Ui::IconButton>(this, st::infoTopBarClose)
			: Ui::CreateChild<Ui::IconButton>(this, st::infoTopBarBack);
		closeBtn->setClickedCallback(_close);
		if (!_inLayer) {
			closeBtn->moveToLeft(0, 0);
		}
		const auto title = Ui::CreateChild<Ui::FlatLabel>(this, u"Channel Info"_q, st::boxTitle);
		title->moveToLeft(_inLayer ? 22 : 64, 17);
		const auto content = _scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(this));
		FillChannelInfo(content.data(), controller, userId, crl::guard(this, [=] {
			_close();
		}));
		sizeValue() | rpl::on_next([=](QSize size) {
			if (_inLayer) {
				closeBtn->moveToRight(0, 0, size.width());
			}
			_scroll->setGeometry(0, st::infoTopBarHeight, size.width(), std::max(0, size.height() - st::infoTopBarHeight));
			content->resizeToWidth(size.width());
			if (!_inLayer && isVisible()) {
				InvokeQueued(this, [=] { adaptToLayer(); });
			}
		}, lifetime());
	}
	bool showInternal(not_null<Window::SectionMemento*> memento, const Window::SectionShow &params) override;
	std::shared_ptr<Window::SectionMemento> createMemento() override;
	bool floatPlayerHandleWheelEvent(QEvent *e) override { return false; }
	QRect floatPlayerAvailableRect() override { return QRect(mapToGlobal(QPoint()), size()); }
protected:
	void paintEvent(QPaintEvent *e) override {
		if (animatingShow()) {
			Window::SectionWidget::paintEvent(e);
			return;
		}
		QPainter p(this);
		p.fillRect(e->rect(), st::windowBg);
	}
	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			_close();
		} else {
			Window::SectionWidget::keyPressEvent(e);
		}
	}
private:
	void adaptToLayer();
	int _userId;
	bool _inLayer = false;
	Window::Column _column = Window::Column::Second;
	Fn<void()> _close;
	object_ptr<Ui::ScrollArea> _scroll;
};

class ChannelInfoLayer final : public Ui::LayerWidget {
public:
	ChannelInfoLayer(not_null<Window::SessionController*> controller, int userId)
	: Ui::LayerWidget(nullptr)
	, _controller(controller)
	, _userId(userId)
	, _content(this, controller, userId, [=] { closeLayer(); }) {
		_content->show();
	}
	void parentResized() override;
private:
	not_null<Window::SessionController*> _controller;
	int _userId;
	bool _moving = false;
	object_ptr<ChannelInfoSection> _content;
};

class ChannelInfoMemento final : public Window::SectionMemento {
public:
	explicit ChannelInfoMemento(int userId) : userId(userId) {}
	object_ptr<Ui::LayerWidget> createLayer(not_null<Window::SessionController*> controller,
			const QRect &geometry) override {
		return geometry.width() >= Info::LayerWidget::MinimalSupportedWidth()
			? object_ptr<ChannelInfoLayer>(controller, userId) : nullptr;
	}
	object_ptr<Window::SectionWidget> createWidget(QWidget *parent,
			not_null<Window::SessionController*> controller,
			Window::Column column, const QRect &geometry) override {
		auto result = object_ptr<ChannelInfoSection>(parent, controller, userId, nullptr, column);
		result->setGeometry(geometry);
		return result;
	}
	int userId;
};

void ChannelInfoSection::adaptToLayer() {
	if (_inLayer
			|| _column == Window::Column::Third
			|| !isVisible()
			|| window()->width() < Info::LayerWidget::MinimalSupportedWidth()) return;
	_inLayer = true;
	const auto navigation = controller();
	const auto memento = createMemento();
	navigation->showBackFromStack();
	navigation->showSection(memento, Window::SectionShow(
		Window::SectionShow::Way::Forward, anim::type::instant));
}

void ChannelInfoLayer::parentResized() {
	if (_moving || !parentWidget()) return;
	const auto size = parentWidget()->size();
	if (size.width() < Info::LayerWidget::MinimalSupportedWidth()) {
		_moving = true;
		InvokeQueued(this, [=] {
			_controller->hideSpecialLayer(anim::type::instant);
		});
		_controller->showSection(std::make_shared<ChannelInfoMemento>(_userId),
			Window::SectionShow(Window::SectionShow::Way::Forward,
				anim::type::instant, anim::activation::background));
		return;
	}
	const auto width = std::min(420, size.width() - 2 * st::infoMinimalLayerMargin);
	const auto height = std::max(0, size.height() - 2 * st::infoMinimalLayerMargin);
	setGeometry((size.width() - width) / 2, (size.height() - height) / 2, width, height);
	_content->setGeometry(rect());
}

bool ChannelInfoSection::showInternal(not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) {
	const auto channel = dynamic_cast<ChannelInfoMemento*>(memento.get());
	return channel && channel->userId == _userId;
}

std::shared_ptr<Window::SectionMemento> ChannelInfoSection::createMemento() {
	return std::make_shared<ChannelInfoMemento>(_userId);
}

class GroupInfoMemento;

class GroupInfoSection final : public Window::SectionWidget {
public:
	GroupInfoSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		int userId,
		Fn<void()> close = nullptr,
		Window::Column column = Window::Column::Second)
	: Window::SectionWidget(parent, controller)
	, _userId(userId)
	, _inLayer(bool(close))
	, _column(column)
	, _close(close ? std::move(close) : Fn<void()>([=] { controller->showBackFromStack(); }))
	, _scroll(this, st::defaultScrollArea) {
		const auto closeBtn = _inLayer
			? Ui::CreateChild<Ui::IconButton>(this, st::infoTopBarClose)
			: Ui::CreateChild<Ui::IconButton>(this, st::infoTopBarBack);
		closeBtn->setClickedCallback(_close);
		if (!_inLayer) {
			closeBtn->moveToLeft(0, 0);
		}
		const auto title = Ui::CreateChild<Ui::FlatLabel>(this, u"Group Info"_q, st::boxTitle);
		title->moveToLeft(_inLayer ? 22 : 64, 17);
		const auto content = _scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(this));
		FillGroupInfo(content.data(), controller, userId, crl::guard(this, [=] {
			_close();
		}));
		sizeValue() | rpl::on_next([=](QSize size) {
			if (_inLayer) {
				closeBtn->moveToRight(0, 0, size.width());
			}
			_scroll->setGeometry(0, st::infoTopBarHeight, size.width(), std::max(0, size.height() - st::infoTopBarHeight));
			content->resizeToWidth(size.width());
			if (!_inLayer
					&& _column != Window::Column::Third
					&& isVisible()) {
				InvokeQueued(this, [=] { adaptToLayer(); });
			}
		}, lifetime());
	}
	bool showInternal(not_null<Window::SectionMemento*> memento, const Window::SectionShow &params) override;
	std::shared_ptr<Window::SectionMemento> createMemento() override;
	bool floatPlayerHandleWheelEvent(QEvent *e) override { return false; }
	QRect floatPlayerAvailableRect() override { return QRect(mapToGlobal(QPoint()), size()); }
protected:
	void paintEvent(QPaintEvent *e) override {
		if (animatingShow()) {
			Window::SectionWidget::paintEvent(e);
			return;
		}
		QPainter p(this);
		p.fillRect(e->rect(), st::windowBg);
	}
	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			_close();
		} else {
			Window::SectionWidget::keyPressEvent(e);
		}
	}
private:
	void adaptToLayer();
	int _userId;
	bool _inLayer = false;
	Window::Column _column = Window::Column::Second;
	Fn<void()> _close;
	object_ptr<Ui::ScrollArea> _scroll;
};

class GroupInfoLayer final : public Ui::LayerWidget {
public:
	GroupInfoLayer(not_null<Window::SessionController*> controller, int userId)
	: Ui::LayerWidget(nullptr)
	, _controller(controller)
	, _userId(userId)
	, _content(this, controller, userId, [=] { closeLayer(); }) {
		_content->show();
	}
	void parentResized() override;
private:
	not_null<Window::SessionController*> _controller;
	int _userId;
	bool _moving = false;
	object_ptr<GroupInfoSection> _content;
};

class GroupInfoMemento final : public Window::SectionMemento {
public:
	explicit GroupInfoMemento(int userId) : userId(userId) {}
	object_ptr<Ui::LayerWidget> createLayer(not_null<Window::SessionController*> controller,
			const QRect &geometry) override {
		return geometry.width() >= Info::LayerWidget::MinimalSupportedWidth()
			? object_ptr<GroupInfoLayer>(controller, userId) : nullptr;
	}
	object_ptr<Window::SectionWidget> createWidget(QWidget *parent,
			not_null<Window::SessionController*> controller,
			Window::Column column, const QRect &geometry) override {
		auto result = object_ptr<GroupInfoSection>(
			parent,
			controller,
			userId,
			nullptr,
			column);
		result->setGeometry(geometry);
		return result;
	}
	int userId;
};

void GroupInfoSection::adaptToLayer() {
	// WHY: Third-column restore must keep history; layer conversion pops the stack.
	if (_inLayer
			|| _column == Window::Column::Third
			|| !isVisible()
			|| window()->width() < Info::LayerWidget::MinimalSupportedWidth()) {
		return;
	}
	_inLayer = true;
	const auto navigation = controller();
	const auto memento = createMemento();
	navigation->showBackFromStack();
	navigation->showSection(memento, Window::SectionShow(
		Window::SectionShow::Way::Forward, anim::type::instant));
}

void GroupInfoLayer::parentResized() {
	if (_moving || !parentWidget()) return;
	const auto size = parentWidget()->size();
	if (size.width() < Info::LayerWidget::MinimalSupportedWidth()) {
		_moving = true;
		InvokeQueued(this, [=] {
			_controller->hideSpecialLayer(anim::type::instant);
		});
		_controller->showSection(std::make_shared<GroupInfoMemento>(_userId),
			Window::SectionShow(Window::SectionShow::Way::Forward,
				anim::type::instant, anim::activation::background));
		return;
	}
	const auto width = std::min(420, size.width() - 2 * st::infoMinimalLayerMargin);
	const auto height = std::max(0, size.height() - 2 * st::infoMinimalLayerMargin);
	setGeometry((size.width() - width) / 2, (size.height() - height) / 2, width, height);
	_content->setGeometry(rect());
}

bool GroupInfoSection::showInternal(not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) {
	const auto group = dynamic_cast<GroupInfoMemento*>(memento.get());
	return group && group->userId == _userId;
}

std::shared_ptr<Window::SectionMemento> GroupInfoSection::createMemento() {
	return std::make_shared<GroupInfoMemento>(_userId);
}

} // namespace

void ShowChannelInfo(not_null<Window::SessionController*> controller, int userId,
		const Window::SectionShow &params) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	controller->showSection(std::make_shared<ChannelInfoMemento>(userId), params);
}

void ShowGroupInfo(not_null<Window::SessionController*> controller, int userId,
		const Window::SectionShow &params) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	controller->showSection(std::make_shared<GroupInfoMemento>(userId), params);
}

std::shared_ptr<Window::SectionMemento> MakeGroupInfoMemento(int chatId) {
	return std::make_shared<GroupInfoMemento>(chatId);
}

std::shared_ptr<Window::SectionMemento> GroupInfoMementoForPeer(
		not_null<PeerData*> peer) {
	if (!OwnsSession(&peer->session()) || !peer->isUser()) {
		return nullptr;
	}
	const auto userId = peerToUser(peer->id).bare;
	if (IsChannel(userId)) {
		return nullptr;
	}
	const auto chat = CoreChatUserId(userId);
	if (!chat || !IsGroup(uint64(*chat))) {
		return nullptr;
	}
	return MakeGroupInfoMemento(*chat);
}

bool UnresolvedCoreGroupPeer(not_null<PeerData*> peer) {
	if (!OwnsSession(&peer->session()) || !peer->isUser() || peer->isSelf()) {
		return false;
	}
	const auto userId = peerToUser(peer->id).bare;
	if (IsSenderUserId(userId)
			|| IsSystemUser(userId)
			|| IsChannel(userId)
			|| IsDirectChat(userId)
			|| ContactForPeer(userId)) {
		return false;
	}
	const auto chat = CoreChatUserId(userId);
	return chat && CoreGroupChatId(*chat) && !IsGroup(uint64(*chat));
}

bool TryShowGroupInfo(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		const Window::SectionShow &params) {
	if (!OwnsSession(&controller->session())
		|| &peer->session() != &controller->session()
		|| !peer->isUser()
		|| peer->isSelf()) {
		return false;
	}
	const auto userId = peerToUser(peer->id).bare;
	if (IsSenderUserId(userId) || IsSystemUser(userId) || IsChannel(userId)) {
		return false;
	}
	if (const auto chat = CoreChatUserId(userId)
		; chat && IsGroup(uint64(*chat))) {
		ShowGroupInfo(controller, *chat, params);
		return true;
	}
	if (IsDirectChat(userId) || ContactForPeer(userId)) {
		return false;
	}
	const auto chat = CoreChatUserId(userId);
	if (!chat || !CoreGroupChatId(*chat)) {
		return false;
	}
	const auto current = CaptureAccountGuard();
	const auto chatId = *chat;
	const auto peerId = peer->id;
	ChannelRequest(
		chatId,
		u"get_full_chat_by_id"_q,
		{},
		crl::guard(controller, [=](QJsonValue value, QString error) {
			if (!OwnsSession(&controller->session())
				|| !current
				|| !current()) {
				return;
			}
			const auto fail = [=](const QString &text) {
				controller->showToast(text);
			};
			if (!error.isEmpty()) {
				fail(error);
				return;
			}
			if (!value.isObject()) {
				fail(kGroupInfoUnreadable);
				return;
			}
			const auto object = value.toObject();
			if (!CoreJsonIdMatches(object, uint64(chatId))) {
				fail(kGroupInfoUnreadable);
				return;
			}
			const auto type = CoreJsonKnownChatType(
				object.value(u"chatType"_q));
			const auto selfTalk = object.value(u"isSelfTalk"_q);
			if ((selfTalk.isBool() && selfTalk.toBool())
					|| (type && *type == CoreChatType::Single)
					|| IsDirectChat(uint64(chatId))) {
				controller->showSection(
					std::make_shared<Info::Memento>(
						controller->session().data().peer(peerId)),
					params);
				return;
			}
			if ((type && (*type == CoreChatType::OutBroadcast
						|| *type == CoreChatType::InBroadcast))
					|| IsChannel(uint64(chatId))) {
				ShowChannelInfo(controller, chatId, params);
				return;
			}
			if ((type && *type == CoreChatType::Group)
					|| IsGroup(uint64(chatId))
					|| CoreGroupChatFromJson(
						object,
						uint64(chatId)).kind == CoreGroupRead::Group) {
				ShowGroupInfo(controller, chatId, params);
				return;
			}
			fail(type ? kGroupInfoNotGroup : kGroupInfoUnreadable);
		}));
	return true;
}

void ShowChannelInvite(
		not_null<Main::Session*> session,
		int userId,
		Fn<void()> onShown) {
	if (!OwnsSession(session)) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto isGroup = IsGroup(uint64(userId));
	LoadChannelInvite(userId, [=](QString text, QString svg, QString error) {
		if (!OwnsSession(session) || (current && !current())) {
			return;
		}
		auto qrImage = QImage();
		if (error.isEmpty() && !svg.isEmpty()) {
			qrImage = QImage(520, 520, QImage::Format_ARGB32_Premultiplied);
			qrImage.fill(Qt::white);
			auto renderer = QSvgRenderer(svg.toUtf8());
			auto painter = QPainter(&qrImage);
			renderer.render(&painter);
		}
		const auto statusText = !error.isEmpty()
			? error
			: (isGroup
				? u"Scan the QR code or share this link to join the group."_q
				: u"Scan the QR code or share this link to subscribe to the channel."_q);
		Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(
				isGroup ? u"Invite to Group"_q : u"Invite to Channel"_q));
			const auto canvas = box->addRow(
				object_ptr<Ui::FixedHeightWidget>(box, 280),
				st::boxRowPadding);
			const auto image = canvas->lifetime().make_state<QImage>(qrImage);
			const auto link = canvas->lifetime().make_state<QString>(text);
			const auto status = box->addRow(
				object_ptr<Ui::FlatLabel>(box, statusText, st::aboutLabel),
				st::boxRowPadding);
			const auto label = box->addRow(
				object_ptr<Ui::FlatLabel>(box, text, st::aboutLabel),
				st::boxRowPadding);
			label->setSelectable(true);
			canvas->paintRequest() | rpl::on_next([=] {
				if (image->isNull()) return;
				auto painter = QPainter(canvas);
				const auto size = std::min({ canvas->width(), canvas->height(), 260 });
				painter.drawImage(
					QRect((canvas->width() - size) / 2, (canvas->height() - size) / 2, size, size),
					*image);
			}, canvas->lifetime());
			const auto weak = QPointer<Ui::GenericBox>(box.get());
			box->addButton(rpl::single(u"Copy Link"_q), [=] {
				if (link->isEmpty()) return;
				QGuiApplication::clipboard()->setText(*link);
				status->setText(u"Link copied."_q);
			});
			box->addLeftButton(rpl::single(u"Share"_q), [=] {
				if (link->isEmpty()) return;
				const auto holder = std::make_shared<QPointer<PeerListBox>>();
				const auto busy = std::make_shared<bool>(false);
				auto picker = std::make_unique<ChooseRecipientBoxController>(session, [=](not_null<Data::Thread*> thread) {
					if (*busy) return;
					*busy = true;
					SendChannelInvite(userId, int(peerToUser(thread->peer()->id).bare), [=](QString error) {
						*busy = false;
						if (!*holder) return;
						if (!error.isEmpty()) { Ui::show(Ui::MakeInformBox(error)); return; }
						(*holder)->closeBox();
						if (weak) status->setText(u"Invitation sent."_q);
					});
				}, [](not_null<Data::Thread*> thread) {
					return thread->peer()->isUser() && !IsReadOnlyChannel(peerToUser(thread->peer()->id).bare);
				});
				Ui::show(Box<PeerListBox>(std::move(picker), [=](not_null<PeerListBox*> pickerBox) {
					*holder = pickerBox.get();
					pickerBox->addButton(tr::lng_cancel(), [=] { pickerBox->closeBox(); });
				}), Ui::LayerOption::KeepOther);
			});
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}), Ui::LayerOption::KeepOther);
		if (onShown) {
			onShown();
		}
	});
}

void ChooseContactToSend(not_null<Main::Session*> session, int userId) {
	if (!OwnsSession(session)) {
		return;
	}
	const auto holder = std::make_shared<QPointer<PeerListBox>>();
	const auto busy = std::make_shared<bool>(false);
	auto controller = std::make_unique<ContactListController>(session, Fn<void(int)>(), false,
		[=](ContactRow contact) {
			if (*busy || !*holder) return;
			*busy = true;
			ShareContact(contact.id, userId, [=](QString error) {
				*busy = false;
				if (!*holder) return;
				if (!error.isEmpty()) { Ui::show(Ui::MakeInformBox(error)); return; }
				(*holder)->closeBox();
			});
		});
	Ui::show(Box<PeerListBox>(std::move(controller), [=](not_null<PeerListBox*> box) {
		*holder = box.get();
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}), Ui::LayerOption::KeepOther);
}

namespace {

class ShareTargetChatController final
	: public PeerListController
	, public base::has_weak_ptr {
public:
	ShareTargetChatController(
			not_null<Main::Session*> session,
			Fn<void(int peerUserId)> chosen)
	: _session(session)
	, _chosen(std::move(chosen)) {
	}

	Main::Session &session() const override { return *_session; }

	void prepare() override {
		delegate()->peerListSetTitle(rpl::single(u"Share contact"_q));
		delegate()->peerListSetSearchMode(PeerListSearchMode::Enabled);
		delegate()->peerListSetAboveSearchWidget(nullptr);
		const auto weak = base::make_weak(this);
		AccountRequest(
			u"get_chatlist_entries"_q,
			{ QJsonValue(), QJsonValue(), QJsonValue() },
			[=](QJsonValue entriesVal, QString) {
				if (!weak) return;
				const auto entries = entriesVal.toArray();
				if (entries.isEmpty()) {
					delegate()->peerListRefreshRows();
					return;
				}
				AccountRequest(
					u"get_chatlist_items_by_entries"_q,
					{ entries },
					[=](QJsonValue itemsVal, QString) {
						if (!weak) return;
						const auto items = itemsVal.toObject();
						for (const auto &entry : entries) {
							const auto chatId = entry.toInt();
							const auto item = items.value(QString::number(chatId)).toObject();
							if (item.value(u"isDeviceTalk"_q).toBool()
								|| item.value(u"chatType"_q).toString() == u"InBroadcast"_q) {
								continue;
							}
							const auto selfTalk = item.value(u"isSelfTalk"_q).toBool();
							const auto targetPeerUser = selfTalk ? 1000000 : chatId;
							auto row = ContactRow();
							row.id = targetPeerUser;
							row.name = selfTalk
								? u"Saved Messages"_q
								: item.value(u"name"_q).toString();
							row.avatar = item.value(u"avatarPath"_q).toString();
							delegate()->peerListAppendRow(
								std::make_unique<ContactListRow>(std::move(row), false));
						}
						delegate()->peerListRefreshRows();
					});
			});
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		if (_chosen) {
			_chosen(int(row->id()));
		}
	}

	void loadMoreRows() override {}

private:
	const not_null<Main::Session*> _session;
	Fn<void(int)> _chosen;
};

} // namespace

void ShowCoreShareContactBox(
		not_null<Window::SessionController*> controller,
		std::uint64_t userId) {
	if (!OwnsSession(&controller->session())
		|| IsSystemUser(userId)
		|| IsGroup(userId)) {
		return;
	}
	const auto weak = base::make_weak(controller);
	const auto openPicker = [=](int contactId) {
		if (!weak || contactId <= 0) {
			return;
		}
		const auto holder = std::make_shared<QPointer<PeerListBox>>();
		const auto busy = std::make_shared<bool>(false);
		auto listController = std::make_unique<ShareTargetChatController>(
			&controller->session(),
			[=](int targetPeerUser) {
				if (*busy || !*holder || !weak) {
					return;
				}
				*busy = true;
				ShareContact(contactId, targetPeerUser, [=](QString error) {
					*busy = false;
					if (!weak) return;
					if (!error.isEmpty()) {
						controller->showToast(error);
						return;
					}
					if (*holder) {
						(*holder)->closeBox();
					}
					controller->hideLayer();
					controller->showToast(u"Contact shared."_q);
					controller->showPeerHistory(peerFromUser(UserId(targetPeerUser)));
				});
			});
		controller->show(Box<PeerListBox>(
			std::move(listController),
			[=](not_null<PeerListBox*> box) {
				*holder = box.get();
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}), Ui::LayerOption::KeepOther);
	};

	if (const auto row = ContactForPeer(userId); row && row->id > 1) {
		openPicker(row->id);
		return;
	}
	if (const auto chat = CoreChatUserId(userId); chat && *chat > 0) {
		AccountRequest(u"get_chat_contacts"_q, QJsonArray{ *chat }, [=](QJsonValue value, QString error) {
			if (!weak) return;
			if (!error.isEmpty()) {
				controller->showToast(error);
				return;
			}
			for (const auto &entry : value.toArray()) {
				const auto cid = entry.toInt();
				if (cid > 1) {
					openPicker(cid);
					return;
				}
			}
			controller->showToast(u"Could not resolve contact to share."_q);
		});
		return;
	}
	controller->showToast(u"Could not resolve contact to share."_q);
}

void ShowJoinInvite(not_null<Window::SessionController*> controller, const QString &url) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto window = base::make_weak(controller);
	const auto findExistingChat = [=](QString targetName, bool channel, Fn<void(int)> done) {
		AccountRequest(u"get_chatlist_entries"_q, { QJsonValue(), QJsonValue(), QJsonValue() }, [=](QJsonValue entriesVal, QString) {
			if (!window) return;
			const auto entries = entriesVal.toArray();
			if (entries.isEmpty()) {
				done(0);
				return;
			}
			AccountRequest(u"get_chatlist_items_by_entries"_q, { entries }, [=](QJsonValue itemsVal, QString) {
				if (!window) return;
				const auto items = itemsVal.toObject();
				auto matchedId = 0;
				for (const auto &entry : entries) {
					const auto chatId = entry.toInt();
					const auto item = items.value(QString::number(chatId)).toObject();
					if (item.value(u"name"_q).toString() != targetName) {
						continue;
					}
					const auto chatType = item.value(u"chatType"_q).toString();
					if (channel
						? (chatType == u"InBroadcast"_q || chatType == u"OutBroadcast"_q)
						: (chatType == u"Group"_q)) {
						matchedId = chatId;
						break;
					}
				}
				done(matchedId);
			});
		});
	};
	const auto openOwnChatByName = [=](QString targetName, bool channel) {
		findExistingChat(targetName, channel, [=](int chatId) {
			if (window && chatId > 0) {
				controller->showPeerHistory(peerFromUser(UserId(chatId)));
			}
		});
	};
	const auto showConfirmBox = [=](QString promptText, QString buttonLabel) {
		if (!window) return;
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(u"Invitation"_q));
			const auto status = box->addRow(
				object_ptr<Ui::FlatLabel>(box, promptText, st::aboutLabel),
				st::boxRowPadding);
			const auto weak = base::make_weak(box);
			const auto busy = std::make_shared<bool>(false);
			box->addButton(rpl::single(buttonLabel), [=] {
				if (*busy) return;
				*busy = true;
				status->setText(u"Joining…"_q);
				JoinInviteChat(url, [=](int chatId, QString error) {
					if (!weak || !window) return;
					*busy = false;
					if (!error.isEmpty()) { status->setText(error); return; }
					box->closeBox();
					QTimer::singleShot(0, crl::guard(controller, [=] {
						controller->showPeerHistory(peerFromUser(UserId(chatId)));
					}));
				});
			});
			box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		}));
	};

	AccountRequest(u"check_qr"_q, { url }, [=](QJsonValue value, QString error) {
		if (!window) return;
		if (!error.isEmpty()) {
			controller->showToast(error);
			return;
		}
		const auto invite = value.toObject();
		const auto kind = invite.value(u"kind"_q).toString();
		if (kind == u"askJoinBroadcast"_q || kind == u"askVerifyGroup"_q) {
			const auto channel = (kind == u"askJoinBroadcast"_q);
			const auto name = invite.value(channel ? u"name"_q : u"grpname"_q).toString();
			findExistingChat(name, channel, [=](int existingChatId) {
				if (!window) return;
				if (existingChatId > 0) {
					controller->showPeerHistory(peerFromUser(UserId(existingChatId)));
					return;
				}
				showConfirmBox(
					(channel ? u"Join channel “%1”?"_q : u"Join group “%1”?"_q).arg(name),
					u"Join"_q);
			});
		} else if (kind == u"askVerifyContact"_q) {
			AccountRequest(u"get_contact"_q, { invite.value(u"contact_id"_q) }, [=](QJsonValue contact, QString failure) {
				if (!window) return;
				if (!failure.isEmpty()) {
					controller->showToast(failure);
					return;
				}
				showConfirmBox(
					u"Chat with %1?"_q.arg(contact.toObject().value(u"displayName"_q).toString()),
					u"Chat"_q);
			});
		} else if (kind == u"withdrawJoinBroadcast"_q || kind == u"reviveJoinBroadcast"_q) {
			openOwnChatByName(invite.value(u"name"_q).toString(), true);
		} else if (kind == u"withdrawVerifyGroup"_q || kind == u"reviveVerifyGroup"_q) {
			openOwnChatByName(invite.value(u"grpname"_q).toString(), false);
		} else if (kind.startsWith(u"withdraw"_q) || kind.startsWith(u"revive"_q)) {
			// Own contact invitation link: do not show the Join/Invitation popup.
			return;
		} else {
			controller->showToast(u"This link is not a contact, group or channel invitation."_q);
		}
	});
}

void ShowSharedContact(not_null<Window::SessionController*> controller, int messageId) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto card = SharedContactData(messageId);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_contact_details_title());
		const auto name = card.value(u"displayName"_q).toString();
		const auto image = std::make_shared<QImage>(QImage::fromData(QByteArray::fromBase64(card.value(u"profileImage"_q).toString().toLatin1())));
		const auto header = box->addRow(object_ptr<Ui::FixedHeightWidget>(box, st::infoProfileCover.height), style::margins());
		const auto empty = std::make_shared<Ui::EmptyUserpic>(Ui::EmptyUserpic::UserpicColor(Ui::EmptyUserpic::ColorIndex(messageId)), name);
		header->paintRequest() | rpl::on_next([=] {
			QPainter p(header);
			const auto size = st::infoProfileCover.photo.photoSize;
			const auto x = (header->width() - size) / 2;
			const auto y = st::infoProfileCover.photoTop;
			if (image->isNull()) { empty->paintCircle(p, x, y, header->width(), size); return; }
			p.setRenderHint(QPainter::Antialiasing);
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			auto clip = QPainterPath();
			clip.addEllipse(QRectF(x, y, size, size));
			p.setClipPath(clip);
			const auto side = std::min(image->width(), image->height());
			p.drawImage(QRect(x, y, size, size), *image, QRect((image->width() - side) / 2, (image->height() - side) / 2, side, side));
		}, header->lifetime());
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(box, name.isEmpty() ? u"Contact"_q : name, st::deltaContactName), st::boxRowPadding, style::al_top);
		const auto bio = box->addRow(object_ptr<Ui::FlatLabel>(box, QString(), st::deltaContactBio), st::boxRowPadding, style::al_top);
		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(box, u"Loading contact…"_q, st::aboutLabel), st::boxRowPadding);
		const auto weak = base::make_weak(box);
		const auto window = base::make_weak(controller);
		const auto contact = std::make_shared<ContactRow>();
		const auto busy = std::make_shared<bool>(false);
		// Core imports the identity/key from the card. A chat is created only on Chat.
		AccountRequest(u"import_vcard"_q, { card.value(u"file"_q) }, [=](QJsonValue ids, QString error) {
			if (!weak) return;
			if (!error.isEmpty() || ids.toArray().isEmpty()) { status->setText(error.isEmpty() ? u"Could not load this contact."_q : error); return; }
			AccountRequest(u"get_contact"_q, { ids.toArray().at(0) }, [=](QJsonValue value, QString failure) {
				if (!weak) return;
				if (!failure.isEmpty()) { status->setText(failure); return; }
				const auto data = value.toObject();
				*contact = ContactRow{ data.value(u"id"_q).toInt(), data.value(u"displayName"_q).toString(), data.value(u"address"_q).toString(), data.value(u"profileImage"_q).toString() };
				label->setText(contact->name);
				bio->setText(data.value(u"status"_q).toString());
				const auto photo = QImage(contact->avatar);
				if (image->isNull() && !photo.isNull()) { *image = photo; header->update(); }
				status->setText(QString());
			});
		});
		box->addButton(rpl::single(u"Chat"_q), [=] {
			if (*busy || contact->id <= 0) return;
			*busy = true;
			OpenContact(*contact, [=](int chatId, QString error) {
				if (!weak || !window) return;
				*busy = false;
				if (!error.isEmpty()) { status->setText(error); return; }
				box->closeBox();
				QTimer::singleShot(0, crl::guard(controller, [=] { controller->showPeerHistory(peerFromUser(UserId(chatId))); }));
			});
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ChooseGroupMembers(not_null<Main::Session*> session,
		Fn<void(std::vector<int>, Fn<void(QString)>)> create) {
	if (!OwnsSession(session)) {
		return;
	}
	LoadAllContacts([=](std::vector<ContactRow> contacts, QString error) {
		if (!OwnsSession(session)) {
			return;
		}
		auto controller = std::make_unique<ContactListController>(
			session,
			Fn<void(int)>(),
			true,
			nullptr,
			std::move(contacts),
			std::move(error));
		const auto raw = controller.get();
		Ui::show(Box<PeerListBox>(std::move(controller), [=](not_null<PeerListBox*> box) {
			const auto weak = base::make_weak(box);
			const auto busy = std::make_shared<bool>(false);
			box->addButton(tr::lng_create_group_create(), [=] {
				if (*busy) return;
				*busy = true;
				create(raw->selectedMembers(), [=](QString error) {
					if (!weak) return;
					*busy = false;
					if (!error.isEmpty()) raw->showError(error);
					else box->closeBox();
				});
			});
			box->addButton(rpl::single(u"Back"_q), [=] { box->closeBox(); });
			box->addTopButton(st::infoTopBarBack, [=] { box->closeBox(); });
		}), Ui::LayerOption::KeepOther);
	});
}

void ShowContacts(
		not_null<Window::SessionController*> controller,
		Fn<void(int)> done) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto weakController = base::make_weak(controller);
	LoadAllContacts([=](std::vector<ContactRow> contacts, QString error) {
		const auto strong = weakController.get();
		if (!strong || !OwnsSession(&strong->session())) {
			return;
		}
		const auto session = &strong->session();
		const auto holder = std::make_shared<QPointer<PeerListBox>>();
		auto list = std::make_unique<ContactListController>(
			session,
			[=](int id) {
				if (*holder) (*holder)->closeBox();
				if (!weakController || !OwnsSession(&weakController->session())) {
					return;
				}
				done(id);
			},
			false,
			nullptr,
			std::move(contacts),
			std::move(error));
		const auto raw = list.get();
		strong->show(Box<PeerListBox>(std::move(list), [=](not_null<PeerListBox*> box) {
			*holder = box.get();
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
			box->addLeftButton(tr::lng_profile_add_contact(), [=] {
				if (const auto s = weakController.get()) {
					ShowInviteQr(s);
				}
			});
			const auto sort = box->lifetime().make_state<QPointer<Ui::IconButton>>();
			*sort = box->addTopButton(st::contactsSortButton, [=] {
				const auto alphabet = raw->toggleSort();
				(*sort)->setIconOverride(alphabet ? &st::contactsSortOnlineIcon : nullptr,
					alphabet ? &st::contactsSortOnlineIconOver : nullptr);
			});
		}));
	});
}

void AskText(
		const QString &title,
		const QString &placeholder,
		const QString &accept,
		Fn<void(QString)> done) {
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(placeholder)));
		const auto submit = [=] {
			const auto text = field->getLastText().trimmed();
			if (text.isEmpty()) {
				field->showError();
				return;
			}
			box->closeBox();
			done(text);
		};
		field->submits() | rpl::on_next(submit, field->lifetime());
		box->setFocusCallback([=] {
			field->setFocusFast();
		});
		box->addButton(rpl::single(accept), submit);
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

void AskChoice(
		const QString &title,
		std::vector<std::pair<QString, Fn<void()>>> options) {
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		for (const auto &[text, callback] : options) {
			const auto button = box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					rpl::single(text),
					st::settingsButtonNoIcon),
				style::margins());
			button->setClickedCallback([=] {
				box->closeBox();
				callback();
			});
		}
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

void ShowInviteQr(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto window = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"QR Invite Code"_q));
		struct PillSlideState {
			Ui::Animations::Simple anim;
			bool toScan = false;
			bool initialized = false;
		};
		const auto tabs = box->addRow(
			object_ptr<Ui::FixedHeightWidget>(box, 38),
			QMargins(
				st::boxRowPadding.left(),
				4,
				st::boxRowPadding.right(),
				12));
		const auto slide = tabs->lifetime().make_state<PillSlideState>();

		class PillTabButton final : public Ui::AbstractButton {
		public:
			PillTabButton(
				QWidget *parent,
				QString text,
				Fn<float64()> activeWeight)
			: AbstractButton(parent)
			, _text(std::move(text))
			, _activeWeight(std::move(activeWeight)) {
				setPointerCursor(true);
			}

		protected:
			void paintEvent(QPaintEvent *) override {
				auto p = QPainter(this);
				auto hq = PainterHighQualityEnabler(p);
				const auto weight = _activeWeight();
				if (weight < 0.5 && (isOver() || isDown())) {
					const auto r = QRectF(rect());
					const auto radius = r.height() / 2.;
					p.setPen(Qt::NoPen);
					p.setBrush(st::windowBgRipple);
					p.drawRoundedRect(r, radius, radius);
				}
				const auto fg = anim::color(
					isOver() ? st::windowFg : st::windowSubTextFg,
					st::activeButtonFg,
					weight);
				p.setPen(fg);
				p.setFont(st::semiboldFont);
				p.drawText(rect(), Qt::AlignCenter, _text);
			}

		private:
			QString _text;
			Fn<float64()> _activeWeight;
		};

		tabs->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(tabs);
			auto hq = PainterHighQualityEnabler(p);
			const auto r = QRectF(tabs->rect());
			const auto radius = r.height() / 2.;
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(r, radius, radius);
			auto border = st::windowSubTextFg->c;
			border.setAlpha(45);
			p.setPen(QPen(border, 1));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);

			const auto pad = 3.;
			const auto innerW = std::max(0., r.width() - 2. * pad);
			const auto innerH = std::max(0., r.height() - 2. * pad);
			const auto half = innerW / 2.;
			const auto progress = slide->anim.value(slide->toScan ? 1. : 0.);
			const auto pillRect = QRectF(
				pad + half * progress,
				pad,
				half,
				innerH);
			p.setPen(Qt::NoPen);
			p.setBrush(st::activeButtonBg);
			p.drawRoundedRect(pillRect, innerH / 2., innerH / 2.);
		}, tabs->lifetime());
		const auto inviteTab = Ui::CreateChild<PillTabButton>(
			tabs,
			u"QR Invite Code"_q,
			[=] { return 1. - slide->anim.value(slide->toScan ? 1. : 0.); });
		const auto scanTab = Ui::CreateChild<PillTabButton>(
			tabs,
			u"Scan QR Code"_q,
			[=] { return slide->anim.value(slide->toScan ? 1. : 0.); });
		tabs->widthValue() | rpl::on_next([=](int width) {
			const auto pad = 3;
			const auto innerW = std::max(0, width - 2 * pad);
			const auto innerH = std::max(0, tabs->height() - 2 * pad);
			const auto half = innerW / 2;
			inviteTab->setGeometry(pad, pad, half, innerH);
			scanTab->setGeometry(pad + half, pad, innerW - half, innerH);
		}, tabs->lifetime());
		const auto canvasWrap = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::FixedHeightWidget>>(box,
				object_ptr<Ui::FixedHeightWidget>(box, 280)),
			st::boxRowPadding);
		const auto canvas = canvasWrap->entity();
		const auto image = canvas->lifetime().make_state<QImage>();
		const auto preview = canvas->lifetime().make_state<QImage>();
		const auto scanning = canvas->lifetime().make_state<bool>(false);
		const auto status = box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Loading…"_q,
				st::aboutLabel),
			st::boxRowPadding,
			style::al_top);
		status->setSelectable(true);
		const auto fieldWrap = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::RpWidget>>(box,
				object_ptr<Ui::RpWidget>(box)));
		const auto fieldRow = fieldWrap->entity();
		const auto field = Ui::CreateChild<Ui::InputField>(
			fieldRow,
			st::defaultInputField,
			rpl::single(u"Paste an invite code"_q));
		const auto pasteImage = Ui::CreateChild<Ui::RoundButton>(
			fieldRow,
			rpl::single(u"Paste"_q),
			st::defaultLightButton);
		const auto layoutFieldRow = [=] {
			const auto w = fieldRow->width();
			if (w <= 0) {
				return;
			}
			const auto gap = 8;
			const auto btnW = pasteImage->width();
			const auto fieldW = std::max(60, w - btnW - gap);
			field->resizeToWidth(fieldW);
			const auto rowH = std::max(field->height(), pasteImage->height());
			fieldRow->resize(w, rowH);
			field->moveToLeft(0, rowH - field->height());
			pasteImage->moveToRight(0, rowH - pasteImage->height());
		};
		fieldRow->widthValue() | rpl::on_next([=](int) {
			layoutFieldRow();
		}, fieldRow->lifetime());
		field->heightValue() | rpl::on_next([=](int) {
			layoutFieldRow();
		}, field->lifetime());

		const auto kMaxCanvasHeight = 280;
		const auto kMinCameraHeight = 140;
		const auto syncCanvasHeight = [=] {
			const auto w = canvas->width();
			if (w <= 0) {
				return;
			}
			auto targetH = kMaxCanvasHeight;
			if (*scanning) {
				const auto src = preview->isNull()
					? QSize(16, 9)
					: preview->size();
				const auto fitted = src.scaled(
					QSize(w, kMaxCanvasHeight),
					Qt::KeepAspectRatio);
				targetH = std::clamp(
					fitted.height(),
					kMinCameraHeight,
					kMaxCanvasHeight);
			}
			if (canvas->height() != targetH) {
				canvas->resize(w, targetH);
			}
		};
		canvas->widthValue() | rpl::on_next([=](int) {
			syncCanvasHeight();
		}, canvas->lifetime());

		canvas->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(canvas);
			auto hq = PainterHighQualityEnabler(p);
			if (*scanning) {
				if (!preview->isNull()) {
					const auto size = preview->size().scaled(
						canvas->size(),
						Qt::KeepAspectRatio);
					const auto target = QRect(
						(canvas->width() - size.width()) / 2,
						(canvas->height() - size.height()) / 2,
						size.width(),
						size.height());
					QPainterPath clip;
					clip.addRoundedRect(QRectF(target), 10., 10.);
					p.setClipPath(clip);
					p.drawImage(target, *preview);
				}
			} else {
				const auto side = std::min(canvas->width(), canvas->height());
				const auto card = QRect(
					(canvas->width() - side) / 2,
					(canvas->height() - side) / 2,
					side,
					side);
				QPainterPath clip;
				clip.addRoundedRect(QRectF(card), 12., 12.);
				p.setClipPath(clip);
				p.fillRect(card, Qt::white);
				if (!image->isNull()) {
					p.drawImage(card, *image);
				}
			}
		}, canvas->lifetime());
		const auto weak = QPointer<Ui::GenericBox>(box.get());
		const auto text = canvas->lifetime().make_state<QString>();
		const auto caption = canvas->lifetime().make_state<QString>(u"Loading…"_q);
		const auto actionsWrap = box->addRow(
			object_ptr<Ui::SlideWrap<Ui::FixedHeightWidget>>(box,
				object_ptr<Ui::FixedHeightWidget>(box, 48)),
			style::margins());
		const auto actions = actionsWrap->entity();
		const auto openImage = Ui::CreateChild<Ui::SettingsButton>(actions,
			rpl::single(u"Open QR image"_q), st::settingsButtonNoIcon);
		actions->widthValue() | rpl::on_next([=](int width) {
			openImage->setGeometry(0, 0, width, 48);
		}, actions->lifetime());
#ifdef DELTA_HAS_QT_MULTIMEDIA
		const auto capture = new QMediaCaptureSession(box);
		const auto camera = new QCamera(capture);
		const auto sink = new QVideoSink(capture);
		// The camera joins the session only once access is given: Qt
		// remembers a camera set without access and never attaches it,
		// so it would stay dark until the app was restarted.
		capture->setVideoSink(sink);
		const auto cameraTimeout = new QTimer(capture);
		cameraTimeout->setSingleShot(true);
		cameraTimeout->setInterval(7000);
		QObject::connect(cameraTimeout, &QTimer::timeout, box, [=] {
			cameraTimeout->stop();
			camera->stop();
			canvasWrap->toggle(false, anim::type::instant);
			status->setText(u"The camera did not provide an image. Open or paste a QR image instead."_q);
		});
		// Bumped whenever the camera is stopped or started, so an answer
		// to an older access request does not start the camera.
		const auto cameraAttempt = canvas->lifetime().make_state<int>(0);
		const auto stopCamera = [=] {
			++*cameraAttempt;
			cameraTimeout->stop();
			camera->stop();
		};
#else // DELTA_HAS_QT_MULTIMEDIA
		const auto stopCamera = [] {};
#endif // DELTA_HAS_QT_MULTIMEDIA
		const auto decode = [=](QImage source, bool silent = false) {
			if (!silent) field->setText(QString());
			if (source.isNull()) {
				if (!silent) status->setText(u"Could not read this image."_q);
				return;
			}
#ifdef DELTA_HAS_ZXING
			if (source.width() > 4096 || source.height() > 4096) {
				source = source.scaled(4096, 4096, Qt::KeepAspectRatio);
			}
			if (source.hasAlphaChannel()) {
				auto opaque = QImage(source.size(), QImage::Format_RGB32);
				opaque.fill(Qt::white);
				{
					auto p = QPainter(&opaque);
					p.drawImage(0, 0, source);
				}
				source = std::move(opaque);
			}
			const auto gray = source.convertToFormat(QImage::Format_Grayscale8);
			const auto result = ZXing::ReadBarcode(ZXing::ImageView(
				gray.constBits(), gray.width(), gray.height(),
				ZXing::ImageFormat::Lum, gray.bytesPerLine()),
				ZXing::ReaderOptions().setFormats(ZXing::BarcodeFormat::QRCode));
			if (!result.isValid()) {
				if (!silent) status->setText(u"No QR code found. Try a clearer image."_q);
				return;
			}
			stopCamera();
			canvasWrap->toggle(false, anim::type::instant);
			field->setText(QString::fromStdString(result.text()));
			status->setText(u"QR code read. Click Join to use this invite."_q);
#else // DELTA_HAS_ZXING
			if (!silent) {
				status->setText(u"QR image decoding is unavailable on this build. Paste an invite link instead."_q);
			}
#endif // DELTA_HAS_ZXING
		};
#ifdef DELTA_HAS_QT_MULTIMEDIA
		const auto timer = canvas->lifetime().make_state<QElapsedTimer>();
		timer->start();
		QObject::connect(sink, &QVideoSink::videoFrameChanged, box,
			[=](const QVideoFrame &frame) {
				if (!*scanning || !camera->isActive()) return;
				*preview = frame.toImage();
				syncCanvasHeight();
				canvas->update();
				if (!preview->isNull()) cameraTimeout->stop();
				if (timer->elapsed() >= 500) {
					timer->restart();
					decode(*preview, true);
				}
			});
		QObject::connect(camera, &QCamera::errorOccurred, box,
			[=](QCamera::Error, const QString &message) {
				if (!*scanning) return;
				cameraTimeout->stop();
				camera->stop();
				canvasWrap->toggle(false, anim::type::instant);
				status->setText(u"Camera unavailable: %1. Open or paste a QR image instead."_q.arg(message));
			});
		const auto startCamera = [=] {
#ifndef DELTA_HAS_ZXING
			// The camera is no use when its frames cannot be decoded.
			status->setText(u"QR image decoding is unavailable on this build. Paste an invite link instead."_q);
#else // !DELTA_HAS_ZXING
			if (QMediaDevices::defaultVideoInput().isNull()) {
				status->setText(u"No camera found. Open or paste a QR image instead."_q);
				return;
			}
			const auto attempt = ++*cameraAttempt;
			const auto cameraDenied = [=] {
				canvasWrap->toggle(false, anim::type::instant);
				status->setText(u"Camera access is off for Deltagram. Turn it on in System Settings → Privacy & Security → Camera, or open or paste a QR image instead."_q);
			};
			*preview = QImage();
			field->setText(QString());
			const auto begin = [=] {
				// Pick the camera now: one may have been unplugged while
				// macOS was asking for access.
				const auto device = QMediaDevices::defaultVideoInput();
				if (device.isNull()) {
					status->setText(u"No camera found. Open or paste a QR image instead."_q);
					return;
				}
				camera->setCameraDevice(device);
				if (!camera->captureSession()) {
					capture->setCamera(camera);
				}
				canvasWrap->toggle(true, anim::type::instant);
				status->setText(u"Point the camera at an invite QR code."_q);
				cameraTimeout->start();
				camera->start();
			};
			// Qt only checks camera access and stays silent when it was
			// never given, so ask for it first, as calls do.
			using Status = Platform::PermissionStatus;
			using Type = Platform::PermissionType;
			switch (Platform::GetPermissionStatus(Type::Camera)) {
			case Status::Granted:
				begin();
				break;
			case Status::Denied:
				cameraDenied();
				break;
			case Status::CanRequest:
				status->setText(u"Allow camera access to scan a QR code."_q);
				Platform::RequestPermission(Type::Camera, [=](Status result) {
					if (!weak || !*scanning || *cameraAttempt != attempt) {
						return;
					}
					if (!field->getLastText().trimmed().isEmpty()) {
						// An invite was typed while macOS was asking.
						status->setText(u"Click Join to use this invite."_q);
					} else if (result == Status::Granted) {
						begin();
					} else {
						cameraDenied();
					}
				});
				break;
			}
#endif // !DELTA_HAS_ZXING
		};
#else // DELTA_HAS_QT_MULTIMEDIA
		const auto startCamera = [=] {
			status->setText(u"Camera scanning is unavailable on this build. Paste an invite link instead."_q);
		};
#endif // DELTA_HAS_QT_MULTIMEDIA
		openImage->setClickedCallback([=] {
			stopCamera();
			canvasWrap->toggle(false, anim::type::instant);
			FileDialog::GetOpenPath(box.get(),
				u"Open QR image"_q,
				u"Images (*.png *.jpg *.jpeg *.webp *.bmp *.svg)"_q,
				[=](FileDialog::OpenResult &&result) {
					if (!weak || result.paths.isEmpty()) return;
					auto reader = QImageReader(result.paths.front());
					reader.setAutoTransform(true);
					decode(reader.read());
				});
		});
		pasteImage->setClickedCallback([=] {
			stopCamera();
			canvasWrap->toggle(false, anim::type::instant);
			const auto clipboard = QGuiApplication::clipboard();
			const auto source = clipboard->image();
			if (!source.isNull()) {
				decode(source);
			} else {
				field->setText(clipboard->text().trimmed());
				status->setText(field->getLastText().isEmpty()
					? u"The clipboard has no image or invite link."_q
					: u"Click Join to use the pasted invite."_q);
			}
		});
		const auto copyLink = [=] {
			if (!text->isEmpty()) {
				QGuiApplication::clipboard()->setText(*text);
				status->setText(u"Link copied."_q);
			}
		};
		const auto joining = box->lifetime().make_state<bool>(false);
		const auto join = [=] {
			if (*joining) return;
			const auto qr = field->getLastText().trimmed();
			if (qr.isEmpty()) {
				field->showError();
				return;
			}
			if (!window
				|| (current && !current())
				|| !OwnsSession(&controller->session())) {
				return;
			}
			*joining = true;
			stopCamera();
			canvasWrap->toggle(false, anim::type::instant);
			status->setText(u"Joining…"_q);
			JoinInviteQr(qr, [=](QString error) {
				if (!weak
					|| !window
					|| (current && !current())
					|| !OwnsSession(&controller->session())) {
					return;
				}
				*joining = false;
				if (!error.isEmpty()) {
					status->setText(error);
					return;
				}
				box->closeBox();
			});
		};
		const auto showCode = [=](bool code) {
			const auto nextScan = !code;
			if (!slide->initialized) {
				slide->initialized = true;
				slide->toScan = nextScan;
				slide->anim.stop();
				tabs->update();
				inviteTab->update();
				scanTab->update();
			} else if (slide->toScan != nextScan) {
				const auto from = slide->anim.value(slide->toScan ? 1. : 0.);
				slide->toScan = nextScan;
				slide->anim.start(
					[=] {
						tabs->update();
						inviteTab->update();
						scanTab->update();
					},
					from,
					nextScan ? 1. : 0.,
					200,
					anim::easeOutCubic);
			}
			stopCamera();
			*scanning = !code;
			syncCanvasHeight();
			canvasWrap->toggle(code, anim::type::instant);
			actionsWrap->toggle(!code, anim::type::instant);
			fieldWrap->toggle(!code, anim::type::instant);
			status->setText(code ? *caption
				: u"Open a QR image, paste a screenshot, or paste an invite link."_q);
			box->setTitle(rpl::single(code
				? u"QR Invite Code"_q : u"Scan QR Code"_q));
			box->clearButtons();
			if (code) {
				box->addButton(rpl::single(u"Copy Link"_q), copyLink);
			} else {
				box->addButton(rpl::single(u"Join"_q), join);
				field->setFocus();
			}
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		};
		showCode(true);
		inviteTab->setClickedCallback([=] { showCode(true); });
		scanTab->setClickedCallback([=] {
			showCode(false);
			startCamera();
		});
		LoadInviteQr([=](
				QString name,
				QString code,
				QString svg,
				QString error) {
			if (!weak
				|| !window
				|| (current && !current())
				|| !OwnsSession(&controller->session())) {
				return;
			}
			if (!error.isEmpty()) {
				*caption = error;
				if (!*scanning) status->setText(error);
				return;
			}
			*text = code;
			auto renderer = QSvgRenderer(svg.toUtf8());
			if (renderer.isValid()) {
				*image = QImage(512, 512, QImage::Format_ARGB32_Premultiplied);
				image->fill(Qt::white);
				auto p = QPainter(image);
				renderer.render(&p);
			}
			*caption = u"Scan to chat with %1"_q.arg(
				name.isEmpty() ? u"me"_q : name);
			if (!*scanning) status->setText(*caption);
			canvas->update();
		});
	}));
}

namespace {

class SecondDeviceSection final : public Settings::Section<SecondDeviceSection> {
public:
	SecondDeviceSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent();
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(u"Add Second Device"_q);
	}

private:
	void setupContent() {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto controller = this->controller();
		const auto session = &controller->session();
		const auto current = CaptureAccountGuard();
		const auto window = base::make_weak(controller);
		const auto weakContent = base::make_weak(content);

		struct State {
			rpl::variable<bool> busy = false;
			int generation = 0;
			Fn<void()> cancel;
		};
		const auto state = content->lifetime().make_state<State>();
		const auto side = st::defaultSubsectionTitlePadding.left();
		const auto skip = st::defaultVerticalListSkip;

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(u"Transfer Profile"_q));

		const auto status = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"This creates a QR code that another device can scan to copy this profile."_q,
				st::boxLabel),
			style::margins(side, skip, side, skip * 2));
		status->setSelectable(true);

		const auto qrWrap = content->add(
			object_ptr<Ui::SlideWrap<Ui::RpWidget>>(
				content,
				object_ptr<Ui::RpWidget>(content)),
			style::margins(side, 0, side, skip * 2));
		const auto canvas = qrWrap->entity();
		canvas->resize(canvas->width(), 280);
		qrWrap->toggle(false, anim::type::instant);
		const auto image = canvas->lifetime().make_state<QImage>();
		canvas->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(canvas);
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::white);
			p.drawRoundedRect(canvas->rect(), 12, 12);
			if (!image->isNull()) {
				const auto qrSide = std::min(canvas->width(), canvas->height()) - 24;
				p.drawImage(
					QRect(
						(canvas->width() - qrSide) / 2,
						(canvas->height() - qrSide) / 2,
						qrSide,
						qrSide),
					*image);
			}
		}, canvas->lifetime());

		const auto startBtn = content->add(
			object_ptr<Ui::RoundButton>(
				content,
				rpl::single(u"Continue"_q),
				st::defaultActiveButton),
			style::margins(side, skip, side, skip));
		startBtn->setFullWidth(0);

		startBtn->setClickedCallback([=] {
			if (state->busy.current()) return;
			if (!window
				|| (current && !current())
				|| !OwnsSession(session)) {
				return;
			}
			state->busy = true;
			const auto generation = ++state->generation;
			status->setText(u"Preparing account…"_q);
			state->cancel = StartSecondDevice(
				[=](QString svg, QString error) {
					if (!weakContent
						|| !window
						|| generation != state->generation
						|| (current && !current())
						|| !OwnsSession(session)) {
						return;
					}
					if (!error.isEmpty() || svg.isEmpty()) {
						status->setText(error.isEmpty()
							? u"Could not create the QR code."_q
							: error);
						return;
					}
					auto renderer = QSvgRenderer(svg.toUtf8());
					if (!renderer.isValid()) {
						status->setText(u"Could not draw the QR code."_q);
						return;
					}
					*image = QImage(520, 520, QImage::Format_ARGB32_Premultiplied);
					image->fill(Qt::white);
					auto p = QPainter(image);
					renderer.render(&p);
					qrWrap->toggle(true, anim::type::normal);
					canvas->update();
					status->setText(
						u"Install Delta Chat on the other device, use the same network, then tap Scan QR Code."_q);
				},
				[=](QString error) {
					if (!weakContent
						|| !window
						|| generation != state->generation
						|| (current && !current())
						|| !OwnsSession(session)) {
						return;
					}
					++state->generation;
					state->cancel = nullptr;
					state->busy = false;
					qrWrap->toggle(false, anim::type::instant);
					if (error.isEmpty()) {
						window->showToast(u"Profile transferred to second device."_q);
						window->showBackFromStack();
						return;
					}
					status->setText(error);
				});
		});

		state->busy.value() | rpl::on_next([=](bool busy) {
			startBtn->setVisible(!busy);
		}, content->lifetime());

		const auto cancel = [=] {
			++state->generation;
			if (!state->busy.current()) return;
			state->busy = false;
			if (const auto stop = std::exchange(state->cancel, nullptr)) {
				stop();
			}
		};
		content->lifetime().add(cancel);

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

} // namespace

void ShowSecondDevice(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	controller->showSection(std::make_shared<Info::Memento>(
		Info::Settings::Tag{ controller->session().user() },
		Info::Section(SecondDeviceSection::Id())));
}

void ShowRelayEditor(
		not_null<Window::SessionController*> controller,
		QJsonObject transport,
		Fn<void()> refreshed) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto window = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto addr = transport.value(u"addr"_q).toString();
		box->setTitle(rpl::single(u"Edit Relay"_q));
		const auto weak = base::make_weak(box);
		const auto asText = [](const QJsonValue &value) {
			return value.isDouble()
				? QString::number(value.toInt())
				: value.toString();
		};
		const auto side = st::boxRowPadding.left();
		const auto skip = st::defaultVerticalListSkip;
		const auto fieldPad = style::margins(side, 0, side, skip * 2);
		const auto email = box->addRow(
			object_ptr<Ui::InputField>(
				box,
				st::defaultInputField,
				rpl::single(u"Email Address"_q),
				addr),
			fieldPad);
		const auto password = box->addRow(
			object_ptr<Ui::InputField>(
				box,
				st::defaultInputField,
				rpl::single(u"Existing Password"_q),
				asText(transport.value(u"password"_q))),
			fieldPad);
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"This login is for advanced users. Do not use an address you're using in another app."_q,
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
		const auto field = [=](const QString &placeholder, const QString &key) {
			return inner->add(
				object_ptr<Ui::InputField>(
					inner,
					st::defaultInputField,
					rpl::single(placeholder),
					asText(transport.value(key))),
				fieldPad);
		};
		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(inner, rpl::single(u"Inbox"_q));
		const auto imapUser = field(u"IMAP login"_q, u"imapUser"_q);
		const auto imapServer = field(u"IMAP server"_q, u"imapServer"_q);
		const auto imapPort = field(u"IMAP port"_q, u"imapPort"_q);
		const auto imapSecurity = field(u"IMAP security"_q, u"imapSecurity"_q);
		Ui::AddSkip(inner);
		Ui::AddDivider(inner);
		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(inner, rpl::single(u"Outbox"_q));
		const auto smtpUser = field(u"SMTP login"_q, u"smtpUser"_q);
		const auto smtpPassword = field(u"SMTP password"_q, u"smtpPassword"_q);
		const auto smtpServer = field(u"SMTP server"_q, u"smtpServer"_q);
		const auto smtpPort = field(u"SMTP port"_q, u"smtpPort"_q);
		const auto smtpSecurity = field(u"SMTP security"_q, u"smtpSecurity"_q);
		Ui::AddSkip(inner);
		more->setClickedCallback([=] {
			advanced->toggle(!advanced->toggled(), anim::type::normal);
		});
		const auto status = box->addRow(
			object_ptr<Ui::FlatLabel>(box, QString(), st::boxDividerLabel),
			style::margins(side, skip, side, skip));
		box->addLeftButton(
			rpl::single(u"Delete"_q),
			[=] {
				if (!window
					|| (current && !current())
					|| !OwnsSession(&controller->session())) {
					return;
				}
				DeleteTransport(addr, [=](QString error) {
					if (!weak
						|| !window
						|| (current && !current())
						|| !OwnsSession(&controller->session())) {
						return;
					}
					if (!error.isEmpty()) {
						status->setText(error);
						return;
					}
					if (refreshed) {
						refreshed();
					}
					box->closeBox();
				});
			},
			st::attentionBoxButton);
		box->addButton(rpl::single(u"Log In"_q), [=] {
			auto next = transport;
			const auto put = [&](const QString &text, const QString &key, bool port) {
				const auto trimmed = text.trimmed();
				if (trimmed.isEmpty()) {
					next.remove(key);
					return;
				}
				if (port) {
					next.insert(key, trimmed.toInt());
				} else {
					next.insert(key, trimmed);
				}
			};
			const auto typed = email->getLastText().trimmed();
			next.insert(u"addr"_q, typed.isEmpty() ? addr : typed);
			put(password->getLastText(), u"password"_q, false);
			put(imapServer->getLastText(), u"imapServer"_q, false);
			put(imapPort->getLastText(), u"imapPort"_q, true);
			put(imapUser->getLastText(), u"imapUser"_q, false);
			put(imapSecurity->getLastText(), u"imapSecurity"_q, false);
			put(smtpServer->getLastText(), u"smtpServer"_q, false);
			put(smtpPort->getLastText(), u"smtpPort"_q, true);
			put(smtpUser->getLastText(), u"smtpUser"_q, false);
			put(smtpPassword->getLastText(), u"smtpPassword"_q, false);
			put(smtpSecurity->getLastText(), u"smtpSecurity"_q, false);
			if (!window
				|| (current && !current())
				|| !OwnsSession(&controller->session())) {
				return;
			}
			status->setText(u"Saving…"_q);
			UpdateTransport(next, [=](QString error) {
				if (!weak
					|| !window
					|| (current && !current())
					|| !OwnsSession(&controller->session())) {
					return;
				}
				if (!error.isEmpty()) {
					status->setText(error);
					return;
				}
				if (refreshed) {
					refreshed();
				}
				box->closeBox();
			});
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void ShowRelays(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto window = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Relays"_q));
		const auto list = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());
		const auto status = box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Messages are sent through these relays."_q,
				st::aboutLabel),
			st::boxRowPadding,
			style::al_top);
		status->setSelectable(true);
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"Paste a relay QR code"_q)));
		const auto rows = list->lifetime().make_state<QVector<QPointer<Ui::RpWidget>>>();
		const auto weak = base::make_weak(box);
		const auto reload = std::make_shared<Fn<void()>>();
		*reload = [=] {
			ListTransports(&controller->session(), [=](QJsonArray transports, QString error) {
				if (!weak
					|| !window
					|| (current && !current())
					|| !OwnsSession(&controller->session())) {
					return;
				}
				for (const auto &row : *rows) {
					if (row) {
						delete row.data();
					}
				}
				rows->clear();
				if (!error.isEmpty()) {
					status->setText(error);
					return;
				}
				status->setText(transports.isEmpty()
					? u"No relays yet. Paste a relay QR code to add one."_q
					: u"Messages are sent through these relays."_q);
				for (const auto &value : transports) {
					const auto transport = value.toObject();
					const auto addr = transport.value(u"addr"_q).toString();
					const auto button = list->add(object_ptr<Ui::SettingsButton>(
						list,
						rpl::single(addr),
						st::settingsButtonNoIcon));
					rows->push_back(button);
					button->setClickedCallback([=] {
						if (!window
							|| (current && !current())
							|| !OwnsSession(&controller->session())) {
							return;
						}
						ShowRelayEditor(controller, transport, [=] {
							if (weak
								&& window
								&& (!current || current())
								&& OwnsSession(&controller->session())) {
								(*reload)();
							}
						});
					});
				}
				list->resizeToWidth(list->width());
			});
		};
		box->addButton(rpl::single(u"Add"_q), [=] {
			const auto qr = field->getLastText().trimmed();
			if (qr.isEmpty()) {
				field->showError();
				return;
			}
			if (!window
				|| (current && !current())
				|| !OwnsSession(&controller->session())) {
				return;
			}
			status->setText(u"Adding relay…"_q);
			AddTransportFromQr(qr, [=](QString error) {
				if (!weak
					|| !window
					|| (current && !current())
					|| !OwnsSession(&controller->session())) {
					return;
				}
				if (!error.isEmpty()) {
					status->setText(error);
					return;
				}
				field->setText(QString());
				(*reload)();
			});
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		(*reload)();
	}));
}

QString AppPickerUrl() {
	auto file = QFile(AppPickerUrlFile());
	if (file.open(QIODevice::ReadOnly)) {
		const auto saved = QString::fromUtf8(file.readAll()).trimmed();
		if (!saved.isEmpty()
			&& saved != u"https://apps.testrun.org"_q
			&& saved != u"https://apps.testrun.org/"_q) {
			return saved;
		}
	}
	return QString::fromUtf8(kDefaultAppPickerUrl);
}

void SetAppPickerUrl(const QString &url) {
	const auto path = AppPickerUrlFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QFile(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return;
	}
	file.write(url.trimmed().toUtf8());
}

namespace {

class AppsBrowser final : public Ui::BotWebView::Delegate {
public:
	explicit AppsBrowser(not_null<Main::Session*> session)
	: _session(session) {
	}

	void open(const QString &url) {
		_panel = Ui::BotWebView::Show({
			.url = url,
			.storageId = _session->local().resolveStorageIdBots(),
			.title = rpl::single(u"Apps"_q),
			.bottom = rpl::single(QString()),
			.delegate = static_cast<Ui::BotWebView::Delegate*>(this),
		});
	}

	Webview::ThemeParams botThemeParams() override {
		return Window::Theme::WebViewParams();
	}
	Ui::Text::MarkedContext botTextContext() override {
		return Core::TextContext({ .session = _session });
	}
	auto botDownloads(bool)
	-> const std::vector<Ui::BotWebView::DownloadsEntry> & override {
		return _downloads;
	}
	void botDownloadsAction(uint32, Ui::BotWebView::DownloadsAction) override {
	}
	bool botHandleLocalUri(QString uri, bool) override {
		if (QUrl(uri).path().endsWith(u".xdc"_q, Qt::CaseInsensitive)) {
			downloadAndSendXdc(uri, QFileInfo(QUrl(uri).path()).fileName(), nullptr);
			return true;
		}
		return false;
	}
	void botHandleInvoice(QString) override {
	}
	void botHandleMenuButton(Ui::BotWebView::MenuButton) override {
	}
	bool botValidateExternalLink(QString uri) override {
		if (QUrl(uri).path().endsWith(u".xdc"_q, Qt::CaseInsensitive)) {
			downloadAndSendXdc(uri, QFileInfo(QUrl(uri).path()).fileName(), nullptr);
			return false;
		}
		return true;
	}
	void botOpenIvLink(QString uri) override {
		QDesktopServices::openUrl(QUrl(uri));
	}
	void botSendData(QByteArray) override {
	}
	void botSwitchInlineQuery(std::vector<QString>, QString) override {
	}
	void botCheckWriteAccess(Fn<void(bool)> callback) override {
		if (callback) {
			callback(false);
		}
	}
	void botAllowWriteAccess(Fn<void(bool)> callback) override {
		if (callback) {
			callback(false);
		}
	}
	bool botStorageWrite(QString key, std::optional<QString> value) override {
		if (value) {
			_storage.insert(key, *value);
		} else {
			_storage.remove(key);
		}
		return true;
	}
	std::optional<QString> botStorageRead(QString key) override {
		const auto found = _storage.constFind(key);
		if (found == _storage.cend()) {
			return std::nullopt;
		}
		return *found;
	}
	void botStorageClear() override {
		_storage.clear();
	}
	void botRequestEmojiStatusAccess(Fn<void(bool)> callback) override {
		if (callback) {
			callback(false);
		}
	}
	void botSharePhone(Fn<void(bool)> callback) override {
		if (callback) {
			callback(false);
		}
	}
	void botInvokeCustomMethod(
			Ui::BotWebView::CustomMethodRequest request) override {
		if (request.callback) {
			request.callback(base::make_unexpected(u"Unsupported."_q));
		}
	}
	void botSetEmojiStatus(
			Ui::BotWebView::SetEmojiStatusRequest request) override {
		if (request.callback) {
			request.callback(u"Unsupported."_q);
		}
	}
	void botDownloadFile(Ui::BotWebView::DownloadFileRequest request) override {
		if (QUrl(request.url).path().endsWith(u".xdc"_q, Qt::CaseInsensitive)
			|| request.name.endsWith(u".xdc"_q, Qt::CaseInsensitive)) {
			downloadAndSendXdc(request.url, request.name, std::move(request.callback));
			return;
		}
		if (request.callback) {
			request.callback(false);
		}
	}

	void downloadAndSendXdc(const QString &url, const QString &name, Fn<void(bool)> done) {
		const auto session = _session;
		const auto window = session->tryResolveWindow();
		const auto peer = window ? window->activeChatCurrent().peer() : nullptr;
		if (!peer) {
			if (window) {
				window->showToast(u"Open a chat first to add a Webxdc app."_q);
			}
			if (done) done(false);
			return;
		}
		const auto userId = int(peerToUser(peer->id).bare);
		const auto current = CaptureAccountGuard();
		const auto weakWindow = base::make_weak(window);
		FetchUrl(url, [=](QByteArray body, QString error) {
			if (!weakWindow || !OwnsSession(session) || (current && !current())) {
				if (done) done(false);
				return;
			}
			if (!error.isEmpty() || body.isEmpty()) {
				weakWindow->showToast(error.isEmpty() ? u"Could not download Webxdc app."_q : error);
				if (done) done(false);
				return;
			}
			auto fileName = QFileInfo(name.isEmpty() ? QUrl(url).fileName() : name).fileName();
			if (!fileName.endsWith(u".xdc"_q, Qt::CaseInsensitive)) {
				fileName += u".xdc"_q;
			}
			auto temp = std::make_shared<QTemporaryFile>(QDir::tempPath() + u"/deltagram-app-XXXXXX.xdc"_q);
			if (!temp->open() || temp->write(body) != body.size() || !temp->flush()) {
				weakWindow->showToast(u"Could not save Webxdc app file."_q);
				if (done) done(false);
				return;
			}
			ComposeDraft draft;
			draft.file = temp->fileName();
			draft.filename = fileName;
			draft.viewType = u"Webxdc"_q;
			SendComposerAttachment(userId, std::move(draft), [=](bool ok) {
				(void)temp;
				if (done) done(ok);
				if (ok && _panel) {
					_panel = nullptr;
				}
			});
		});
	}
	void botResolveButtonEmoji(
			Ui::BotWebView::ResolveButtonEmojiRequest) override {
	}
	void botSendPreparedMessage(
			Ui::BotWebView::SendPreparedMessageRequest) override {
	}
	void botRequestChat(Ui::BotWebView::RequestChatRequest) override {
	}
	void botVerifyAge(int) override {
	}
	void botOpenPrivacyPolicy() override {
	}
	void botShareToStory(Ui::BotWebView::ShareStoryRequest) override {
	}
	void botOpenTermsOfService() override {
	}
	[[nodiscard]] bool matches(not_null<Main::Session*> session) const {
		return _session == session;
	}

	void botClose() override {
		_panel = nullptr;
	}

private:
	const not_null<Main::Session*> _session;
	std::unique_ptr<Ui::BotWebView::Panel> _panel;
	std::vector<Ui::BotWebView::DownloadsEntry> _downloads;
	QHash<QString, QString> _storage;

};

std::unique_ptr<AppsBrowser> AppsWindow;

} // namespace

void ShowApps(not_null<Main::Session*> session) {
	if (!OwnsSession(session)) {
		return;
	}
	auto url = AppPickerUrl().trimmed();
	if (url.isEmpty()) {
		url = QString::fromUtf8(kDefaultAppPickerUrl);
	}
	if (!url.endsWith('/')) {
		url += '/';
	}
	if (!AppsWindow || !AppsWindow->matches(session)) {
		AppsWindow = std::make_unique<AppsBrowser>(session);
		session->lifetime().add([session] {
			if (AppsWindow && AppsWindow->matches(session)) {
				AppsWindow = nullptr;
			}
		});
	}
	AppsWindow->open(url);
}

void ShowBackupExport(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) return;
	const auto current = CaptureAccountGuard();
	const auto owner = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_delta_backup_export_title());
		box->setMaxHeight(st::boxMaxListHeight);
		const auto closed = std::make_shared<bool>(false);
		box->boxClosing() | rpl::on_next([=] { *closed = true; }, box->lifetime());
		AccountViewResets() | rpl::on_next([=](int) { box->closeBox(); }, box->lifetime());
		const auto valid = [=] {
			return !*closed && owner && current && current()
				&& OwnsSession(&owner->session());
		};
		box->addRow(object_ptr<Ui::FlatLabel>(box,
			tr::lng_delta_backup_export_about(), st::boxLabel));
		const auto destination = box->lifetime().make_state<QString>();
		const auto busy = box->lifetime().make_state<bool>(false);
		const auto folder = box->addRow(object_ptr<Ui::SettingsButton>(box,
			tr::lng_delta_backup_export_folder(), st::settingsButtonNoIcon));
		folder->setFocusPolicy(Qt::StrongFocus);
		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(box,
			QString(), st::boxLabel));
		status->setSelectable(true);
		const auto addPassword = [&](rpl::producer<QString> placeholder) {
			const auto row = box->addRow(object_ptr<Ui::RpWidget>(box));
			row->resize(row->width(), st::defaultInputField.heightMin);
			const auto field = Ui::CreateChild<Ui::PasswordInput>(
				row, st::defaultInputField, std::move(placeholder));
			field->setInputMethodHints(Qt::ImhSensitiveData
				| Qt::ImhNoPredictiveText | Qt::ImhHiddenText);
			row->widthValue() | rpl::on_next([=](int width) {
				field->resize(width, field->height());
			}, field->lifetime());
			return field;
		};
		const auto password = addPassword(tr::lng_delta_backup_passphrase_placeholder());
		const auto repeat = addPassword(tr::lng_delta_backup_export_repeat());
		folder->setClickedCallback([=] {
			if (!valid() || *busy) return;
			FileDialog::GetFolder(box.get(), tr::lng_delta_backup_export_folder(tr::now),
				*destination, crl::guard(box, [=](QString &&path) {
					if (!valid() || path.isEmpty()) return;
					*destination = path;
					status->setText(path);
				}));
		});
		const auto button = box->lifetime().make_state<QPointer<Ui::RoundButton>>();
		const auto submit = [=] {
			if (!valid() || *busy) return;
			if (destination->isEmpty()) {
				status->setText(tr::lng_delta_backup_export_folder(tr::now));
				folder->setFocus(Qt::OtherFocusReason);
				return;
			}
			const auto secret = password->getLastText();
			if (secret != repeat->getLastText()) {
				repeat->showError();
				status->setText(tr::lng_delta_backup_export_mismatch(tr::now));
				return;
			}
			*busy = true;
			folder->setDisabled(true);
			password->setDisabled(true);
			repeat->setDisabled(true);
			if (*button) (*button)->setDisabled(true);
			status->setText(tr::lng_delta_backup_export_progress(tr::now));
			ExportProfileBackup(&owner->session(), *destination, secret,
				crl::guard(box, [=](QString directory, QString error) {
					if (!valid()) return;
					if (error.isEmpty()) {
						password->setText(QString());
						repeat->setText(QString());
						status->setText(tr::lng_delta_backup_export_done(tr::now)
							+ u"\n"_q + directory);
						return;
					}
					// Preserve masked values on failure; retry must not silently
					// change a passphrase-protected export into a plain one.
					*busy = false;
					folder->setDisabled(false);
					password->setDisabled(false);
					repeat->setDisabled(false);
					if (*button) (*button)->setDisabled(false);
					status->setText(error + (directory.isEmpty()
						? QString() : u"\n"_q + directory));
				}));
		};
		QObject::connect(password, &Ui::PasswordInput::submitted, password,
			[=](Qt::KeyboardModifiers) { repeat->setFocusFast(); });
		QObject::connect(repeat, &Ui::PasswordInput::submitted, repeat,
			[=](Qt::KeyboardModifiers) { submit(); });
		box->setFocusCallback([=] { folder->setFocus(Qt::OtherFocusReason); });
		*button = box->addButton(tr::lng_delta_backup_export_title(), submit);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

void ShowAppPickerUrl(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"App picker URL"_q));
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Address of the web store used to pick apps. Leave the default to use the public app list."_q,
				st::aboutLabel),
			st::boxRowPadding,
			style::al_top);
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"https://"_q)));
		field->setText(AppPickerUrl());
		box->setFocusCallback([=] { field->setFocusFast(); });
		box->addButton(rpl::single(u"Save"_q), [=] {
			SetAppPickerUrl(field->getLastText().trimmed());
			box->closeBox();
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void ShowCreateGroup(Fn<void(int)> done) {
	constexpr auto kSelfContactId = 1;
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"New Group"_q));
		const auto name = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"Group name"_q)));
		const auto description = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(u"Description"_q),
			QString()));
		const auto imagePath = box->lifetime().make_state<QString>();
		const auto photo = box->addRow(
			object_ptr<Ui::SettingsButton>(
				box,
				rpl::single(u"Add group photo"_q),
				st::settingsButtonNoIcon),
			style::margins());
		const auto photoName = box->addRow(
			object_ptr<Ui::FlatLabel>(box, QString(), st::aboutLabel),
			st::boxRowPadding);
		photo->setClickedCallback([=] {
			const auto path = QFileDialog::getOpenFileName(
				box,
				u"Group photo"_q,
				QString(),
				u"Images (*.png *.jpg *.jpeg *.webp)"_q);
			if (path.isEmpty()) {
				return;
			}
			*imagePath = path;
			photoName->setText(QFileInfo(path).fileName());
		});
		const auto members = box->lifetime().make_state<
			std::vector<std::pair<int, QString>>>();
		members->push_back({ kSelfContactId, u"You"_q });
		const auto count = box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"1 member"_q,
				st::aboutLabel),
			st::boxRowPadding);
		const auto list = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());
		const auto error = box->addRow(
			object_ptr<Ui::FlatLabel>(box, QString(), st::aboutLabel),
			st::boxRowPadding);
		error->setSelectable(true);
		const auto busy = box->lifetime().make_state<bool>(false);
		const auto contains = [=](int id) {
			return std::any_of(
				members->begin(),
				members->end(),
				[&](const auto &row) { return row.first == id; });
		};
		const auto rebuild = box->lifetime().make_state<Fn<void()>>();
		*rebuild = [=] {
			list->clear();
			count->setText(members->size() == 1
				? u"1 member"_q
				: u"%1 members"_q.arg(members->size()));
			const auto add = list->add(object_ptr<Ui::SettingsButton>(
				list,
				rpl::single(u"Add members"_q),
				st::settingsButtonNoIcon));
			add->setClickedCallback([=] {
				box->uiShow()->showBox(Box([=](not_null<Ui::GenericBox*> picker) {
					picker->setTitle(rpl::single(u"Add members"_q));
					const auto chosen = picker->lifetime().make_state<
						std::vector<std::pair<int, QString>>>();
					const auto rows = picker->addRow(
						object_ptr<Ui::VerticalLayout>(picker),
						style::margins());
					const auto status = picker->addRow(
						object_ptr<Ui::FlatLabel>(
							picker,
							u"Loading…"_q,
							st::aboutLabel),
						st::boxRowPadding);
					ListContacts([=](
							std::vector<ContactRow> contacts,
							QString failure) {
						if (!failure.isEmpty()) {
							status->setText(failure);
							return;
						}
						auto shown = 0;
						for (const auto &contact : contacts) {
							if (contact.id == kSelfContactId
								|| contains(contact.id)) {
								continue;
							}
							++shown;
							const auto id = contact.id;
							const auto label = contact.name;
							const auto check = rows->add(
								object_ptr<Ui::Checkbox>(
									rows,
									label,
									false,
									st::defaultCheckbox));
							check->checkedChanges(
							) | rpl::on_next([=](bool checked) {
								const auto found = std::find_if(
									chosen->begin(),
									chosen->end(),
									[&](const auto &row) {
										return row.first == id;
									});
								if (checked && found == chosen->end()) {
									chosen->push_back({ id, label });
								} else if (!checked && found != chosen->end()) {
									chosen->erase(found);
								}
							}, check->lifetime());
						}
						status->setText(shown
							? QString()
							: u"No contacts to add."_q);
					});
					picker->addButton(rpl::single(u"Add"_q), [=] {
						for (const auto &row : *chosen) {
							if (!contains(row.first)) {
								members->push_back(row);
							}
						}
						picker->closeBox();
						(*rebuild)();
					});
					picker->addButton(tr::lng_cancel(), [=] {
						picker->closeBox();
					});
				}));
			});
			for (const auto &row : *members) {
				const auto id = row.first;
				const auto label = (id == kSelfContactId)
					? row.second
					: u"%1 — Remove"_q.arg(row.second);
				const auto button = list->add(object_ptr<Ui::SettingsButton>(
					list,
					rpl::single(label),
					st::settingsButtonNoIcon));
				if (id == kSelfContactId) {
					continue;
				}
				button->setClickedCallback([=] {
					members->erase(
						std::remove_if(
							members->begin(),
							members->end(),
							[&](const auto &entry) {
								return entry.first == id;
							}),
						members->end());
					(*rebuild)();
				});
			}
		};
		(*rebuild)();
		const auto submit = [=] {
			if (*busy) {
				return;
			}
			const auto title = name->getLastText().trimmed();
			if (title.isEmpty()) {
				name->showError();
				return;
			}
			*busy = true;
			error->setText(u"Creating…"_q);
			auto ids = std::vector<int>();
			ids.reserve(members->size());
			for (const auto &row : *members) {
				ids.push_back(row.first);
			}
			CreateGroup(
				title,
				description->getLastText().trimmed(),
				ids,
				*imagePath,
				[=](int chatId, QString failure) {
					*busy = false;
					if (!failure.isEmpty() || chatId <= 0) {
						error->setText(failure.isEmpty()
							? u"Could not create the group."_q
							: failure);
						return;
					}
					box->closeBox();
					done(chatId);
				});
		};
		name->submits() | rpl::on_next([=] { submit(); }, name->lifetime());
		box->setFocusCallback([=] { name->setFocusFast(); });
		box->addButton(rpl::single(u"Create"_q), submit);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ConfirmContactBlocking(not_null<Window::SessionController*> controller,
		int contactId, QString name, bool blocked, Fn<void()> changed) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	controller->show(Ui::MakeConfirmBox({
		.text = blocked
			? u"Block %1? You can unblock this contact in Settings. Your existing messages and drafts will be kept."_q.arg(name)
			: u"Unblock %1?"_q.arg(name),
		.confirmed = crl::guard(controller, [=](Fn<void()> close) {
			close();
			if (!current || !current()) return;
			SetContactBlocked(contactId, blocked, crl::guard(controller, [=](QString error) {
				if (!current()) return;
				controller->showToast(error.isEmpty()
					? (blocked ? u"Contact blocked."_q : u"Contact unblocked."_q) : error);
				if (changed) changed();
			}));
		}),
		.confirmText = rpl::single(blocked ? u"Block"_q : u"Unblock"_q),
		.confirmStyle = blocked ? &st::attentionBoxButton : &st::defaultBoxButton,
	}), Ui::LayerOption::KeepOther);
}

void ChooseContactToBlock(not_null<Window::SessionController*> controller, Fn<void()> changed) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto holder = std::make_shared<QPointer<PeerListBox>>();
	auto list = std::make_unique<ContactListController>(&controller->session(), nullptr, false,
		crl::guard(controller, [=](ContactRow contact) {
			if (*holder) (*holder)->closeBox();
			if (current && current()) ConfirmContactBlocking(controller, contact.id, contact.name, true, changed);
		}));
	controller->show(Box<PeerListBox>(std::move(list), [=](not_null<PeerListBox*> box) {
		*holder = box.get();
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}), Ui::LayerOption::KeepOther);
}

bool CanManageContactBlocking(uint64 userId) {
	if (const auto contact = ContactForPeer(userId)) {
		return contact->id > 9;
	}
	return CoreIdFitsInt(userId) && IsDirectChat(userId) && !IsSystemUser(userId);
}

void ManageContactBlocking(not_null<Window::SessionController*> controller, uint64 userId) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	const auto inspect = crl::guard(controller, [=](int id) {
		if (!current || !current() || id <= 9) return;
		AccountRequest(u"get_contact"_q, { id }, crl::guard(controller, [=](QJsonValue value, QString error) {
			if (!current()) return;
			const auto state = CoreContactBlocked({{u"result"_q, value}}, id);
			if (!error.isEmpty() || !state) {
				controller->showToast(u"The contact state could not be checked. Try again after reconnecting."_q);
				return;
			}
			const auto name = value.toObject().value(u"displayName"_q).toString();
			ConfirmContactBlocking(controller, id, name, !*state);
		}));
	});
	if (const auto contact = ContactForPeer(userId)) {
		inspect(contact->id);
	} else if (CoreIdFitsInt(userId) && IsDirectChat(userId) && !IsSystemUser(userId)) {
		ChannelRequest(int(userId), u"get_full_chat_by_id"_q, {},
			crl::guard(controller, [=](QJsonValue value, QString error) {
				if (!current || !current()) return;
				const auto chat = value.toObject();
				const auto contacts = chat.value(u"contactIds"_q).toArray();
				if (!error.isEmpty() || chat.value(u"chatType"_q).toString() != u"Single"_q
					|| contacts.size() != 1 || contacts.first().toInt() <= 9
					|| contacts.first().toDouble() != contacts.first().toInt()) {
					controller->showToast(u"This conversation's contact could not be checked."_q);
					return;
				}
				inspect(contacts.first().toInt());
			}));
	}
}

void ShowSavedReplies(not_null<Window::SessionController*> controller) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto current = CaptureAccountGuard();
	LoadSavedReplies(crl::guard(controller, [=](std::vector<SavedReply> replies, QString error) {
		if (!current || !current()) return;
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(u"Saved replies"_q));
			box->setWidth(st::boxWideWidth);
			box->setMaxHeight(style::ConvertScale(480));
			const auto info = !error.isEmpty() ? error : replies.empty()
				? u"There are no notification replies to review."_q
				: u"Replies saved from notifications. Your conversation drafts are kept separately."_q;
			box->addRow(object_ptr<Ui::FlatLabel>(box, info, st::aboutLabel), st::boxRowPadding);
			for (const auto &reply : replies) {
				const auto status = !reply.durable ? u"Not saved yet"_q
					: reply.state == ReplyState::Pending ? u"Not sent"_q
					: reply.state == ReplyState::Attempted ? u"Send outcome unknown"_q : u"Sent"_q;
				const auto button = box->addRow(object_ptr<Ui::SettingsButton>(box,
					rpl::single(reply.chatName), st::settingsButtonNoIcon), style::margins());
				box->addRow(object_ptr<Ui::FlatLabel>(box, status, st::aboutLabel), st::boxRowPadding);
				button->setClickedCallback(crl::guard(controller, [=] {
					box->closeBox();
					if (!current()) return;
					controller->show(Box([=](not_null<Ui::GenericBox*> detail) {
						detail->setTitle(rpl::single(reply.chatName));
						detail->setWidth(st::boxWideWidth);
						detail->setMaxHeight(style::ConvertScale(480));
						const auto explanation = reply.state == ReplyState::Attempted
							? u"This reply may already have been sent. Check the conversation before dismissing it. It will not be sent again automatically."_q
							: reply.state == ReplyState::Sent ? u"This reply was sent. You can dismiss its saved record."_q
							: u"This reply has not been sent. You can send it or discard it."_q;
						detail->addRow(object_ptr<Ui::FlatLabel>(detail, explanation, st::aboutLabel), st::boxRowPadding);
						const auto text = detail->addRow(object_ptr<Ui::FlatLabel>(detail, reply.text, st::aboutLabel), st::boxRowPadding);
						text->setSelectable(true);
						const auto copy = detail->addRow(object_ptr<Ui::SettingsButton>(detail,
							rpl::single(u"Copy reply"_q), st::settingsButtonNoIcon), style::margins());
						copy->setClickedCallback([=] { if (current()) QGuiApplication::clipboard()->setText(reply.text); });
						if (reply.userId > 0) {
							const auto open = detail->addRow(object_ptr<Ui::SettingsButton>(detail,
								rpl::single(u"Open conversation"_q), st::settingsButtonNoIcon), style::margins());
							open->setClickedCallback(crl::guard(controller, [=] {
								detail->closeBox();
								if (current()) controller->showPeerHistory(peerFromUser(UserId(reply.userId)));
							}));
						}
						const auto finished = crl::guard(controller, [=](QString error) {
							if (!current()) return;
							if (!error.isEmpty()) controller->showToast(error);
							ShowSavedReplies(controller);
						});
						if (reply.state == ReplyState::Pending) detail->addButton(rpl::single(u"Send"_q), [=] {
							detail->closeBox();
							if (current()) SendSavedReply(reply, finished);
						});
						detail->addButton(rpl::single(u"Dismiss"_q), crl::guard(controller, [=] {
							detail->closeBox();
							if (!current()) return;
							controller->show(Ui::MakeConfirmBox({
								.text = reply.state == ReplyState::Pending
									? u"Discard this unsent notification reply?"_q
									: u"Dismiss this saved reply? Any message already sent stays in the conversation."_q,
								.confirmed = [=](Fn<void()> close) {
									close();
									if (current()) DiscardSavedReply(reply, finished);
								},
								.confirmText = rpl::single(u"Dismiss"_q),
								.confirmStyle = &st::attentionBoxButton,
							}));
						}));
						detail->addButton(tr::lng_close(), [=] { detail->closeBox(); });
					}));
				}));
			}
			box->addButton(rpl::single(u"Refresh"_q), crl::guard(controller, [=] {
				box->closeBox();
				if (current()) ShowSavedReplies(controller);
			}));
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	}));
}

void ShowMessageInfo(not_null<Window::SessionController*> controller, int messageId) {
	if (!OwnsSession(&controller->session())) {
		return;
	}
	const auto weak = base::make_weak(controller);
	MessageInfo(messageId, [=](QString text, QString error) {
		if (!weak) return;
		const auto content = error.isEmpty() ? text : error;
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(u"Message info"_q));
			box->setMaxHeight(style::ConvertScale(480));
			const auto label = box->addRow(
				object_ptr<Ui::FlatLabel>(box, content, st::aboutLabel),
				st::boxRowPadding);
			label->setSelectable(true);
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	});
}

void ShowAccountSwitcher(not_null<Window::SessionController*> controller) {
	const auto weakController = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		auto boxStyle = box->lifetime().make_state<style::Box>(st::defaultBox);
		boxStyle->shadowIgnoreTopSkip = true;
		box->setStyle(*boxStyle);
		box->setTitle(rpl::single(u"Accounts"_q));
		box->setWidth(st::boxWidth);
		box->setMaxHeight(style::ConvertScale(460));

		struct Entry {
			bool isCore = false;
			int coreId = 0;
			Main::Account *tgAccount = nullptr;
			QString name;
			QString subtitle;
			QString searchBlob;
			QString avatarPath;
			QImage avatarImage;
			QColor color;
			QString initial;
			bool active = false;
			int unreadCount = 0;
		};

		const auto loadRectPhoto = [](const QString &path, int size) {
			if (path.isEmpty() || !QFileInfo::exists(path)) {
				return QImage();
			}
			const auto ratio = style::DevicePixelRatio();
			const auto px = size * ratio;
			auto img = QImage(path);
			if (img.isNull()) {
				return QImage();
			}
			auto scaled = img.scaled(
				px,
				px,
				Qt::KeepAspectRatioByExpanding,
				Qt::SmoothTransformation);
			const auto x = (scaled.width() - px) / 2;
			const auto y = (scaled.height() - px) / 2;
			auto cropped = scaled.copy(x, y, px, px)
				.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			cropped.setDevicePixelRatio(ratio);
			return cropped;
		};

		class AccountSwitcherRow final : public Ui::AbstractButton {
		public:
			AccountSwitcherRow(
				QWidget *parent,
				const Entry &entry)
			: AbstractButton(parent)
			, _entry(entry) {
				resize(st::boxWidth, st::defaultPeerListItem.height);
				setPointerCursor(true);
				if (_entry.isCore) {
					ProfileUnreadCountValue(_entry.coreId) | rpl::on_next([=](int count) {
						_entry.unreadCount = count;
						update();
					}, lifetime());
					ProfilePausedValue(_entry.coreId) | rpl::on_next([=](bool paused) {
						_paused = paused;
						_grayAvatar = paused
							? GrayProfileAvatar(_entry.avatarImage)
							: QImage();
						setAccessibleName(paused ? u"%1, off"_q.arg(_entry.name) : _entry.name);
						update();
					}, lifetime());
				}
			}

			void setSelected(bool selected) {
				if (_selected != selected) {
					_selected = selected;
					update();
				}
			}

			void setContextActions(
					Fn<void()> togglePaused,
					Fn<void()> moveToTop,
					Fn<void()> openSettings,
					Fn<void()> remove) {
				_togglePaused = std::move(togglePaused);
				_moveToTop = std::move(moveToTop);
				_openSettings = std::move(openSettings);
				_remove = std::move(remove);
			}

		protected:
			void contextMenuEvent(QContextMenuEvent *e) override {
				if (!_moveToTop && !_openSettings && !_remove) {
					return;
				}
				_popup = base::make_unique_q<Ui::PopupMenu>(
					this,
					st::popupMenuWithIcons);
				if (_togglePaused) {
					_popup->addAction(
						ProfilePowerLabel(_paused),
						_togglePaused,
						&st::menuIconPowerUsage);
				}
				if (_moveToTop) {
					_popup->addAction(
						u"Move to top"_q,
						_moveToTop,
						&st::menuIconPin);
				}
				if (_openSettings) {
					_popup->addAction(
						u"Settings"_q,
						_openSettings,
						&st::menuIconSettings);
				}
				if (_remove) {
					_popup->addAction(
						u"Delete"_q,
						_remove,
						&st::menuIconDelete);
				}
				_popup->popup(e->globalPos());
				e->accept();
			}

			void paintEvent(QPaintEvent *) override {
				auto p = QPainter(this);
				auto hq = PainterHighQualityEnabler(p);
				const auto over = isOver() || isDown() || _selected;
				if (over) {
					p.fillRect(rect(), st::windowBgOver);
				}

				const auto padX = st::boxRowPadding.left();
				const auto avatarSize = 36;
				const auto avatarTop = (height() - avatarSize) / 2;
				const auto avatarRect = QRect(padX, avatarTop, avatarSize, avatarSize);

				QPainterPath clip;
				clip.addEllipse(QRectF(avatarRect));
				p.save();
				p.setClipPath(clip);
				const auto &avatar = _paused ? _grayAvatar : _entry.avatarImage;
				if (!avatar.isNull()) {
					p.drawImage(avatarRect, avatar);
				} else if (_entry.tgAccount && _entry.tgAccount->sessionExists()) {
					const auto user = _entry.tgAccount->session().user();
					if (const auto cloud = user->userpicCloudImage(_tgView)) {
						p.drawImage(avatarRect, *cloud);
					} else {
						p.fillRect(avatarRect, _entry.color);
						p.setPen(Qt::white);
						p.setFont(st::semiboldFont);
						p.drawText(avatarRect, Qt::AlignCenter, _entry.initial);
					}
				} else {
					p.fillRect(avatarRect, _paused ? QColor(128, 128, 128) : _entry.color);
					p.setPen(Qt::white);
					p.setFont(st::semiboldFont);
					p.drawText(avatarRect, Qt::AlignCenter, _entry.initial);
				}
				p.restore();

				if (_entry.active && !_paused) {
					p.setPen(QPen(st::windowActiveTextFg->c, 2));
					p.setBrush(Qt::NoBrush);
					p.drawEllipse(QRectF(avatarRect).adjusted(1, 1, -1, -1));
				}

				const auto textLeft = padX + avatarSize + 12;
				const auto status = _paused ? u"Off"_q : (_entry.active ? u"Active"_q : QString());
				const auto statusWidth = status.isEmpty() ? 0 : 48;
				const auto unreadStr = (_entry.unreadCount > 999)
					? u"999+"_q
					: (_entry.unreadCount > 0 ? QString::number(_entry.unreadCount) : QString());
				const auto unreadBadgeW = unreadStr.isEmpty()
					? 0
					: std::max(20, st::dialogsUnreadFont->width(unreadStr) + 12);
				auto rightControlsW = 0;
				if (statusWidth > 0) {
					rightControlsW += statusWidth + 8;
				}
				if (unreadBadgeW > 0) {
					rightControlsW += unreadBadgeW + 8;
				}
				const auto textRight = width() - padX - rightControlsW;
				const auto availW = std::max(0, textRight - textLeft);

				p.setPen(_paused ? st::windowSubTextFg : st::windowFg);
				p.setFont(st::semiboldFont);
				const auto nameStr = st::semiboldFont->elided(_entry.name, availW);
				if (_entry.subtitle.isEmpty()) {
					p.drawText(
						QRect(textLeft, 0, availW, height()),
						Qt::AlignVCenter | Qt::AlignLeft,
						nameStr);
				} else {
					const auto nameH = st::semiboldFont->height;
					const auto subH = st::normalFont->height;
					const auto totalH = nameH + subH + 2;
					const auto topY = (height() - totalH) / 2;
					p.drawText(
						QRect(textLeft, topY, availW, nameH),
						Qt::AlignVCenter | Qt::AlignLeft,
						nameStr);
					p.setPen(st::windowSubTextFg);
					p.setFont(st::normalFont);
					p.drawText(
						QRect(textLeft, topY + nameH + 2, availW, subH),
						Qt::AlignVCenter | Qt::AlignLeft,
						st::normalFont->elided(_entry.subtitle, availW));
				}

				auto rightX = width() - padX;
				if (statusWidth > 0) {
					const auto pillH = 20;
					const auto pillRect = QRect(
						rightX - statusWidth,
						(height() - pillH) / 2,
						statusWidth,
						pillH);
					const auto fg = _paused ? st::windowSubTextFg : st::windowActiveTextFg;
					auto bg = fg->c;
					bg.setAlpha(36);
					p.setPen(Qt::NoPen);
					p.setBrush(bg);
					p.drawRoundedRect(pillRect, 6, 6);
					p.setPen(fg);
					p.setFont(st::boxTextFont);
					p.drawText(pillRect, Qt::AlignCenter, status);
					rightX -= statusWidth + 8;
				}

				if (unreadBadgeW > 0) {
					const auto badgeH = 20;
					const auto badgeRect = QRect(
						rightX - unreadBadgeW,
						(height() - badgeH) / 2,
						unreadBadgeW,
						badgeH);
					p.setPen(Qt::NoPen);
					p.setBrush(st::dialogsUnreadBg);
					p.drawRoundedRect(badgeRect, badgeH / 2, badgeH / 2);
					p.setPen(st::dialogsUnreadFg);
					p.setFont(st::dialogsUnreadFont);
					p.drawText(badgeRect, Qt::AlignCenter, unreadStr);
				}
			}

		private:
			Entry _entry;
			mutable Ui::PeerUserpicView _tgView;
			QImage _grayAvatar;
			bool _selected = false;
			bool _paused = false;
			Fn<void()> _togglePaused;
			Fn<void()> _moveToTop;
			Fn<void()> _openSettings;
			Fn<void()> _remove;
			base::unique_qptr<Ui::PopupMenu> _popup;
		};

		struct State {
			std::vector<Entry> all;
			std::vector<Entry> visible;
			std::vector<QPointer<AccountSwitcherRow>> rows;
			int selected = -1;
			QString query;
			QPointer<Ui::VerticalLayout> listHost;
			QPointer<Ui::InputField> search;
			QJsonArray coreAccounts;
			Fn<void()> refreshProfiles;
		};
		const auto state = box->lifetime().make_state<State>();

		const auto topWrap = box->setPinnedToTopContent(
			object_ptr<Ui::PaddingWrap<Ui::InputField>>(
				box,
				object_ptr<Ui::InputField>(
					box,
					st::dialogsFilter,
					tr::lng_dlg_filter()),
				QMargins(
					st::boxRowPadding.left(),
					st::boxRowPadding.top(),
					st::boxRowPadding.right(),
					st::boxRowPadding.top())));
		const auto search = topWrap->entity();
		state->search = search;
		search->customUpDown(true);

		const auto container = box->verticalLayout();
		state->listHost = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		const auto activateEntry = [=](const Entry &entry) {
			const auto strong = weakController.get();
			box->closeBox();
			if (!strong || entry.active) {
				return;
			}
			if (entry.isCore) {
				auto &domain = Core::App().domain();
				if (!UsesCoreBackend(&domain.active())) {
					for (const auto &[idx, account] : domain.accounts()) {
						if (UsesCoreBackend(account.get())) {
							domain.activate(account.get());
							break;
						}
					}
				}
				SwitchProfile(entry.coreId, crl::guard(strong, [=](QString error) {
					if (!error.isEmpty()) {
						strong->showToast(error);
					}
				}));
			} else if (entry.tgAccount) {
				Core::App().domain().activate(entry.tgAccount);
			}
		};

		const auto updateSelection = [=](int next) {
			if (state->rows.empty()) {
				state->selected = -1;
				return;
			}
			const auto count = int(state->rows.size());
			state->selected = std::clamp(next, 0, count - 1);
			for (auto i = 0; i < count; ++i) {
				if (const auto row = state->rows[i]) {
					row->setSelected(i == state->selected);
				}
			}
		};

		const auto rebuildVisible = [=] {
			if (!state->listHost) {
				return;
			}
			while (state->listHost->count() > 0) {
				delete state->listHost->widgetAt(0);
			}
			state->rows.clear();
			state->visible.clear();

			const auto q = state->query.trimmed();
			for (const auto &entry : state->all) {
				if (q.isEmpty() || entry.searchBlob.contains(q, Qt::CaseInsensitive)) {
					state->visible.push_back(entry);
				}
			}

			if (state->visible.empty()) {
				state->listHost->add(
					object_ptr<Ui::FlatLabel>(
						state->listHost,
						rpl::single(u"No matching accounts"_q),
						st::aboutLabel),
					QMargins(
						st::boxRowPadding.left(),
						24,
						st::boxRowPadding.right(),
						24));
				state->selected = -1;
			} else {
				for (const auto &entry : state->visible) {
					const auto row = state->listHost->add(
						object_ptr<AccountSwitcherRow>(state->listHost, entry));
					row->setClickedCallback([=] {
						activateEntry(entry);
					});
					const auto openSettings = [=] {
						const auto strong = weakController.get();
						box->closeBox();
						if (!strong) {
							return;
						}
						if (entry.isCore) {
							auto &domain = Core::App().domain();
							if (!UsesCoreBackend(&domain.active())) {
								for (const auto &[idx, account] : domain.accounts()) {
									if (UsesCoreBackend(account.get())) {
										domain.activate(account.get());
										break;
									}
								}
							}
							if (entry.active) {
								strong->showSettings();
							} else {
								SwitchProfile(
									entry.coreId,
									crl::guard(strong, [=](QString error) {
										if (!error.isEmpty()) {
											strong->showToast(error);
										} else {
											strong->showSettings();
										}
									}));
							}
						} else if (entry.tgAccount) {
							Core::App().domain().activate(entry.tgAccount);
							if (const auto w = strong->widget()->sessionController()) {
								w->showSettings();
							}
						}
					};
					if (entry.isCore) {
						const auto id = entry.coreId;
						const auto name = entry.name;
						row->setContextActions(
							[=] {
								ToggleProfilePaused(id, crl::guard(box, [=](QString error) {
									if (!error.isEmpty()) {
										if (const auto strong = weakController.get()) {
											strong->showToast(error);
										}
									}
								}));
							},
							[=] {
								const auto strong = weakController.get();
								if (!strong) {
									return;
								}
								MoveProfileToTop(
									id,
									crl::guard(strong, [=](QString error) {
										if (!error.isEmpty()) {
											strong->show(Ui::MakeInformBox(error));
										} else if (state->refreshProfiles) {
											state->refreshProfiles();
										}
									}));
							},
							openSettings,
							[=] {
								const auto strong = weakController.get();
								if (!strong) {
									return;
								}
								strong->show(Ui::MakeConfirmBox({
									.text = u"Delete profile %1?"_q.arg(name),
									.confirmed = crl::guard(strong, [=](Fn<void()> close) {
										close();
										RemoveProfile(
											id,
											crl::guard(strong, [=](QString error) {
												if (!error.isEmpty()) {
													strong->show(Ui::MakeInformBox(error));
												} else if (state->refreshProfiles) {
													state->refreshProfiles();
												}
											}));
									}),
									.confirmText = u"Delete"_q,
									.confirmStyle = &st::attentionBoxButton,
								}));
							});
					} else {
						row->setContextActions(nullptr, nullptr, openSettings, nullptr);
					}
					state->rows.push_back(row);
				}
				state->selected = -1;
			}
			state->listHost->resizeToWidth(st::boxWidth);
		};

		const auto rebuildAll = [=](const QJsonArray &coreAccounts) {
			state->coreAccounts = coreAccounts;
			state->all.clear();

			const auto &domain = Core::App().domain();
			const auto activeAccount = &domain.active();
			const auto coreIsActive = UsesCoreBackend(activeAccount);

			for (const auto &value : coreAccounts) {
				const auto account = value.toObject();
				if (account.value(u"kind"_q).toString() != u"Configured"_q) {
					continue;
				}
				Entry e;
				e.isCore = true;
				e.coreId = account.value(u"id"_q).toInt();
				e.name = account.value(u"displayName"_q).toString().trimmed();
				if (e.name.isEmpty()) {
					e.name = u"Profile"_q;
				}
				e.subtitle = account.value(u"privateTag"_q).toString().trimmed();
				e.color = QColor(account.value(u"color"_q).toString());
				if (!e.color.isValid()) {
					e.color = QColor(0x5A, 0x8F, 0xC7);
				}
				e.initial = e.name.left(1).toUpper();
				e.avatarPath = account.value(u"profileImage"_q).toString();
				e.avatarImage = loadRectPhoto(e.avatarPath, 36);
				e.active = coreIsActive && account.value(u"selected"_q).toBool();
				e.searchBlob = e.name + u' ' + e.subtitle + u" core delta"_q;
				state->all.push_back(std::move(e));
			}

			for (const auto &account : domain.orderedAccounts()) {
				if (UsesCoreBackend(account) || !account->sessionExists()) {
					continue;
				}
				const auto user = account->session().user();
				Entry e;
				e.isCore = false;
				e.tgAccount = account;
				e.name = user->name().trimmed();
				if (e.name.isEmpty()) {
					e.name = u"Telegram"_q;
				}
				const auto uname = user->username();
				e.subtitle = uname.isEmpty()
					? u"Telegram"_q
					: (u"@"_q + uname + u" · Telegram"_q);
				e.color = QColor(0x2A, 0x8B, 0xF2);
				e.initial = e.name.left(1).toUpper();
				e.active = (account == activeAccount);
				e.unreadCount = account->session().data().unreadBadge();
				e.searchBlob = e.name + u' ' + uname + u" telegram"_q;
				state->all.push_back(std::move(e));
			}

			rebuildVisible();
		};

		search->changes() | rpl::on_next([=] {
			state->query = search->getLastText();
			rebuildVisible();
		}, search->lifetime());

		search->submits() | rpl::on_next([=] {
			const auto idx = (state->selected >= 0)
				? state->selected
				: (!state->query.trimmed().isEmpty() && !state->visible.empty()
					? 0
					: -1);
			if (idx >= 0 && idx < int(state->visible.size())) {
				activateEntry(state->visible[idx]);
			}
		}, search->lifetime());

		search->cancelled() | rpl::on_next([=] {
			box->closeBox();
		}, search->lifetime());

		base::install_event_filter(search->rawTextEdit(), [=](not_null<QEvent*> e) {
			if (e->type() == QEvent::KeyPress) {
				const auto key = static_cast<QKeyEvent*>(e.get())->key();
				if (key == Qt::Key_Down) {
					updateSelection(state->selected < 0 ? 0 : state->selected + 1);
					return base::EventFilterResult::Cancel;
				} else if (key == Qt::Key_Up) {
					if (state->selected >= 0) {
						updateSelection(state->selected - 1);
					}
					return base::EventFilterResult::Cancel;
				}
			}
			return base::EventFilterResult::Continue;
		});

		box->setFocusCallback([=] {
			search->setFocusFast();
		});

		state->refreshProfiles = crl::guard(box, [=] {
			ListProfiles(crl::guard(box, [=](QJsonArray accounts) {
				rebuildAll(accounts);
			}));
		});

		if (const auto cached = CachedProfiles(); !cached.isEmpty()) {
			rebuildAll(cached);
		} else {
			rebuildAll(QJsonArray());
		}
		state->refreshProfiles();

		if (UsesCoreBackend(&controller->session())) {
			box->addLeftButton(rpl::single(u"Add Profile"_q), [=] {
				const auto strong = weakController.get();
				box->closeBox();
				if (strong) {
					strong->widget()->showDeltaAddProfile();
				}
			});
		}
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

void AttachCoreForwardProfileSelector(
		not_null<PeerListBox*> box,
		std::shared_ptr<ChatHelpers::Show> show,
		std::vector<int> sourceMessageIds,
		Fn<void()> successCallback) {
	if (sourceMessageIds.empty()) {
		return;
	}
	const auto srcAccountId = ActiveAccountId();
	if (srcAccountId <= 0) {
		return;
	}

	struct ProfileEntry {
		int id = 0;
		QString name;
		QString subtitle;
		QColor color;
		QString initial;
		QString avatarPath;
		QImage avatar;
	};

	struct ChatRowEntry {
		int id = 0;
		QString name;
		QString subtitle;
		QColor color;
		QString initial;
		QString avatarPath;
		QImage avatar;
		bool isSelfTalk = false;
	};

	const auto loadCirclePhoto = [](const QString &path, int size) -> QImage {
		if (path.isEmpty()) {
			return {};
		}
		auto reader = QImageReader(path);
		reader.setAutoTransform(true);
		const auto raw = reader.read();
		if (raw.isNull()) {
			return {};
		}
		const auto side = std::min(raw.width(), raw.height());
		const auto cropped = raw.copy(
			(raw.width() - side) / 2,
			(raw.height() - side) / 2,
			side,
			side);
		const auto scaled = cropped.scaled(
			size * 2,
			size * 2,
			Qt::KeepAspectRatioByExpanding,
			Qt::SmoothTransformation);
		auto out = QImage(size * 2, size * 2, QImage::Format_ARGB32_Premultiplied);
		out.fill(Qt::transparent);
		{
			auto p = QPainter(&out);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			QPainterPath clip;
			clip.addEllipse(0, 0, size * 2, size * 2);
			p.setClipPath(clip);
			p.drawImage(QRect(0, 0, size * 2, size * 2), scaled);
		}
		out.setDevicePixelRatio(2.0);
		return out;
	};

	struct State {
		int srcAccountId = 0;
		int selectedAccountId = 0;
		QString query;
		int requestSerial = 0;
		bool forwarding = false;
		std::vector<ProfileEntry> profiles;
		std::vector<ChatRowEntry> chats;
		QString statusText;
		QPointer<Ui::AbstractButton> selectorButton;
		QPointer<Ui::RpWidget> overlay;
		QPointer<Ui::ScrollArea> scroll;
		QPointer<Ui::VerticalLayout> listLayout;
		base::unique_qptr<Ui::PopupMenu> menu;
		Fn<void()> updateButtonGeometry;
		Fn<void()> loadChats;
		Fn<void()> rebuildList;
	};

	const auto state = box->lifetime().make_state<State>();
	state->srcAccountId = srcAccountId;
	state->selectedAccountId = srcAccountId;

	const auto currentProfile = [=]() -> const ProfileEntry* {
		for (const auto &p : state->profiles) {
			if (p.id == state->selectedAccountId) {
				return &p;
			}
		}
		return state->profiles.empty() ? nullptr : &state->profiles.front();
	};

	// Cross-profile chat list overlay (covers PeerListContent below the Search bar).
	const auto overlay = Ui::CreateChild<Ui::RpWidget>(box.get());
	state->overlay = overlay;
	overlay->hide();
	overlay->paintRequest() | rpl::on_next([=](QRect clip) {
		auto p = QPainter(overlay);
		p.fillRect(clip, st::boxBg);
	}, overlay->lifetime());

	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(overlay, st::defaultScrollArea);
	state->scroll = scroll;
	const auto listLayout = scroll->setOwnedWidget(
		object_ptr<Ui::VerticalLayout>(scroll));
	state->listLayout = listLayout;

	rpl::combine(
		box->sizeValue(),
		box->multiSelectHeightValue()
	) | rpl::on_next([=](QSize size, int top) {
		const auto h = std::max(0, size.height() - top);
		overlay->setGeometry(0, top, size.width(), h);
		scroll->setGeometry(0, 0, size.width(), h);
		listLayout->resizeToWidth(size.width());
	}, overlay->lifetime());

	const auto weakBox = base::make_weak(box);
	const auto msgIdsJson = [&] {
		QJsonArray arr;
		for (const auto id : sourceMessageIds) {
			arr.append(id);
		}
		return arr;
	}();

	const auto forwardToOtherProfile = [=](const ChatRowEntry &chat) {
		if (state->forwarding) {
			return;
		}
		const auto rpc = SharedRpc();
		if (!rpc) {
			return;
		}
		state->forwarding = true;
		const auto dstAccountId = state->selectedAccountId;
		const auto chatId = chat.id;
		const auto chatName = chat.name;
		const auto prof = currentProfile();
		const auto profileName = prof ? prof->name : u"Profile"_q;
		rpc->call(
			u"forward_messages_to_account"_q,
			{ state->srcAccountId, msgIdsJson, dstAccountId, chatId },
			crl::guard(box, [=](QJsonObject reply) {
				state->forwarding = false;
				if (reply.contains(u"error"_q)) {
					const auto errObj = reply.value(u"error"_q).toObject();
					const auto msg = errObj.value(u"message"_q).toString();
					show->showToast(msg.isEmpty()
						? u"Could not forward message."_q
						: msg);
					return;
				}
				if (const auto strong = weakBox.get()) {
					strong->closeBox();
				}
				if (successCallback) {
					successCallback();
				}
				show->showToast(u"Forwarded to %1 (%2)"_q.arg(chatName, profileName));
			}));
	};

	state->rebuildList = [=] {
		if (!state->listLayout) {
			return;
		}
		state->listLayout->clear();
		if (!state->statusText.isEmpty()) {
			auto label = object_ptr<Ui::FlatLabel>(
				state->listLayout.data(),
				state->statusText,
				st::membersAbout);
			state->listLayout->add(
				std::move(label),
				style::margins(16, 24, 16, 16),
				style::al_top);
			state->listLayout->resizeToWidth(scroll->width());
			return;
		}
		for (const auto &entry : state->chats) {
			const auto row = state->listLayout->add(
				object_ptr<Ui::AbstractButton>(state->listLayout.data()));
			row->setFixedHeight(56);
			row->paintRequest() | rpl::on_next([=](QRect clip) {
				auto p = QPainter(row);
				p.fillRect(clip, row->isOver() ? st::windowBgOver : st::boxBg);

				const auto photoSize = 42;
				const auto photoX = 16;
				const auto photoY = (row->height() - photoSize) / 2;
				if (entry.isSelfTalk) {
					Ui::EmptyUserpic::PaintSavedMessages(
						p,
						photoX,
						photoY,
						row->width(),
						photoSize);
				} else if (!entry.avatar.isNull()) {
					p.setRenderHint(QPainter::SmoothPixmapTransform, true);
					p.drawImage(
						QRect(photoX, photoY, photoSize, photoSize),
						entry.avatar);
				} else {
					p.setRenderHint(QPainter::Antialiasing, true);
					p.setPen(Qt::NoPen);
					p.setBrush(entry.color);
					p.drawEllipse(photoX, photoY, photoSize, photoSize);
					p.setPen(Qt::white);
					p.setFont(st::semiboldFont);
					p.drawText(
						QRect(photoX, photoY, photoSize, photoSize),
						Qt::AlignCenter,
						entry.initial);
				}

				const auto textX = photoX + photoSize + 12;
				const auto textW = std::max(0, row->width() - textX - 16);
				const auto hasSub = !entry.subtitle.isEmpty();

				p.setFont(st::semiboldFont);
				p.setPen(st::windowFg);
				const auto elidedName = st::semiboldFont->elided(
					entry.name,
					textW);
				if (hasSub) {
					Ui::DrawTextLeft(p, textX, 9, row->width(), elidedName);
					p.setFont(st::normalFont);
					p.setPen(st::windowSubTextFg);
					const auto elidedSub = st::normalFont->elided(
						entry.subtitle,
						textW);
					Ui::DrawTextLeft(p, textX, 30, row->width(), elidedSub);
				} else {
					p.drawText(
						QRect(textX, 0, textW, row->height()),
						Qt::AlignVCenter | Qt::AlignLeft,
						elidedName);
				}
			}, row->lifetime());
			row->setClickedCallback([=] {
				forwardToOtherProfile(entry);
			});
		}
		state->listLayout->resizeToWidth(scroll->width());
	};

	state->loadChats = [=] {
		if (state->selectedAccountId == state->srcAccountId) {
			overlay->hide();
			return;
		}
		overlay->show();
		overlay->raise();
		const auto rpc = SharedRpc();
		if (!rpc) {
			state->chats.clear();
			state->statusText = u"Core is unavailable."_q;
			state->rebuildList();
			return;
		}
		const auto serial = ++state->requestSerial;
		const auto dstAccountId = state->selectedAccountId;
		const auto trimmedQuery = state->query.trimmed();
		state->chats.clear();
		state->statusText = u"Loading chats…"_q;
		state->rebuildList();

		rpc->call(
			u"get_chatlist_entries"_q,
			{
				dstAccountId,
				QJsonValue(),
				trimmedQuery.isEmpty() ? QJsonValue() : QJsonValue(trimmedQuery),
				QJsonValue(),
			},
			crl::guard(box, [=](QJsonObject reply) {
				if (serial != state->requestSerial
					|| dstAccountId != state->selectedAccountId) {
					return;
				}
				const auto entries = reply.value(u"result"_q).toArray();
				if (entries.isEmpty()) {
					state->chats.clear();
					state->statusText = trimmedQuery.isEmpty()
						? u"No chats in this profile."_q
						: u"No chats found."_q;
					state->rebuildList();
					return;
				}
				rpc->call(
					u"get_chatlist_items_by_entries"_q,
					{ dstAccountId, entries },
					crl::guard(box, [=](QJsonObject itemsReply) {
						if (serial != state->requestSerial
							|| dstAccountId != state->selectedAccountId) {
							return;
						}
						const auto items = itemsReply.value(u"result"_q).toObject();
						std::vector<ChatRowEntry> selfRows;
						std::vector<ChatRowEntry> normalRows;
						for (const auto &entryVal : entries) {
							const auto chatId = entryVal.toInt();
							if (chatId <= 0) {
								continue;
							}
							const auto item = items.value(QString::number(chatId)).toObject();
							if (item.value(u"kind"_q).toString() != u"ChatListItem"_q) {
								continue;
							}
							if (item.value(u"isDeviceTalk"_q).toBool()) {
								continue;
							}
							const auto chatType = item.value(u"chatType"_q).toString();
							if (chatType == u"InBroadcast"_q) {
								continue;
							}
							ChatRowEntry row;
							row.id = chatId;
							row.isSelfTalk = item.value(u"isSelfTalk"_q).toBool();
							row.name = row.isSelfTalk
								? u"Saved Messages"_q
								: item.value(u"name"_q).toString().trimmed();
							if (row.name.isEmpty()) {
								row.name = u"Chat"_q;
							}
							if (row.isSelfTalk) {
								row.subtitle = u"Forward messages here for quick access"_q;
							} else if (chatType == u"Group"_q) {
								row.subtitle = u"Group"_q;
							} else if (chatType == u"OutBroadcast"_q) {
								row.subtitle = u"Channel"_q;
							} else {
								const auto s1 = item.value(u"summaryText1"_q).toString().trimmed();
								const auto s2 = item.value(u"summaryText2"_q).toString().trimmed();
								row.subtitle = !s1.isEmpty() && !s2.isEmpty()
									? (s1 + u": "_q + s2)
									: (!s2.isEmpty() ? s2 : s1);
							}
							row.color = QColor(item.value(u"color"_q).toString());
							if (!row.color.isValid()) {
								row.color = QColor(0x5A, 0x8F, 0xC7);
							}
							row.initial = row.name.left(1).toUpper();
							row.avatarPath = item.value(u"avatarPath"_q).toString();
							if (!row.isSelfTalk && !row.avatarPath.isEmpty()) {
								row.avatar = loadCirclePhoto(row.avatarPath, 42);
							}
							if (row.isSelfTalk) {
								selfRows.push_back(std::move(row));
							} else {
								normalRows.push_back(std::move(row));
							}
						}
						state->chats.clear();
						for (auto &r : selfRows) {
							state->chats.push_back(std::move(r));
						}
						for (auto &r : normalRows) {
							state->chats.push_back(std::move(r));
						}
						state->statusText = state->chats.empty()
							? (trimmedQuery.isEmpty()
								? u"No chats in this profile."_q
								: u"No chats found."_q)
							: QString();
						state->rebuildList();
					}));
			}));
	};

	box->appendQueryChangedCallback([=](const QString &q) {
		state->query = q;
		if (state->selectedAccountId != state->srcAccountId) {
			state->loadChats();
		}
	});

	// Top-right profile selector pill button in the "Forward to..." header.
	// Note: ShowForwardMessagesBox calls box->clearButtons() on every selection
	// change (including immediately after box creation), which destroys all
	// BoxLayerWidget::_topButtons. Parenting directly to the BoxLayerWidget
	// keeps the selector alive across clearButtons() calls.
	const auto headerParent = box->parentWidget()
		? box->parentWidget()
		: static_cast<QWidget*>(box.get());
	const auto selectorBtn = Ui::CreateChild<Ui::AbstractButton>(headerParent);
	state->selectorButton = selectorBtn;
	selectorBtn->setCursor(style::cur_pointer);
	box->lifetime().add([weakBtn = QPointer<Ui::AbstractButton>(selectorBtn)] {
		if (weakBtn) {
			delete weakBtn.data();
		}
	});

	state->updateButtonGeometry = [=] {
		if (!state->selectorButton) {
			return;
		}
		const auto prof = currentProfile();
		const auto name = prof ? prof->name : u"Profile"_q;
		const auto maxNameW = 128;
		const auto nameW = std::min(
			st::semiboldFont->width(name),
			maxNameW);
		const auto pillW = 6 + 22 + 6 + nameW + 6 + 8 + 8;
		const auto totalW = pillW + 14;
		state->selectorButton->resize(totalW, st::boxTitleHeight);
		if (const auto parent = state->selectorButton->parentWidget()) {
			state->selectorButton->moveToRight(0, 0, parent->width());
			state->selectorButton->raise();
		}
		state->selectorButton->update();
	};

	selectorBtn->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(selectorBtn);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const auto prof = currentProfile();
		const auto name = prof ? prof->name : u"Profile"_q;
		const auto pillH = 30;
		const auto pillY = (selectorBtn->height() - pillH) / 2;
		const auto pillW = std::max(0, selectorBtn->width() - 14);
		const auto pillRect = QRectF(0, pillY, pillW, pillH);

		p.setPen(Qt::NoPen);
		p.setBrush((selectorBtn->isOver() || state->menu)
			? st::windowBgRipple->c
			: st::windowBgOver->c);
		p.drawRoundedRect(pillRect, pillH / 2.0, pillH / 2.0);

		const auto avatarSize = 22;
		const auto avatarX = 5;
		const auto avatarY = pillY + (pillH - avatarSize) / 2;
		if (prof && !prof->avatar.isNull()) {
			p.drawImage(
				QRect(avatarX, avatarY, avatarSize, avatarSize),
				prof->avatar);
		} else {
			p.setBrush(prof ? prof->color : QColor(0x5A, 0x8F, 0xC7));
			p.drawEllipse(avatarX, avatarY, avatarSize, avatarSize);
			p.setPen(Qt::white);
			p.setFont(st::semiboldFont);
			p.drawText(
				QRect(avatarX, avatarY, avatarSize, avatarSize),
				Qt::AlignCenter,
				prof ? prof->initial : u"P"_q);
		}

		const auto textX = avatarX + avatarSize + 6;
		const auto chevronW = 8;
		const auto textW = std::max(0, pillW - textX - chevronW - 12);
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg->c);
		const auto elided = st::semiboldFont->elided(name, textW);
		p.drawText(
			QRect(textX, pillY, textW, pillH),
			Qt::AlignVCenter | Qt::AlignLeft,
			elided);

		const auto cx = pillW - 12.0;
		const auto cy = pillY + pillH / 2.0 - 1.5;
		QPainterPath chev;
		chev.moveTo(cx - 3.5, cy);
		chev.lineTo(cx, cy + 3.5);
		chev.lineTo(cx + 3.5, cy);
		auto pen = QPen(st::windowSubTextFg->c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		p.drawPath(chev);
	}, selectorBtn->lifetime());

	class ProfileMenuItem final : public Ui::Menu::ItemBase {
	public:
		ProfileMenuItem(
			not_null<Ui::Menu::Menu*> parent,
			const style::Menu &st,
			QString label,
			QImage avatar,
			QColor color,
			QString initial,
			bool current,
			Fn<void()> callback)
		: ItemBase(parent, st)
		, _st(st)
		, _label(std::move(label))
		, _avatar(std::move(avatar))
		, _color(color)
		, _initial(std::move(initial))
		, _current(current) {
			setText(_label);
			setActionTriggered(std::move(callback));
			enableMouseSelecting();
			const auto w = std::clamp(
				12 + 26 + 10 + _st.itemStyle.font->width(_label) + 34,
				170,
				260);
			setMinWidth(w);
			fitToMenuWidth();
		}

		bool isEnabled() const override {
			return true;
		}

	protected:
		int contentHeight() const override {
			return 40;
		}
		void paintEvent(QPaintEvent *e) override {
			auto p = QPainter(this);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			const auto selected = isSelected();
			p.fillRect(rect(), selected ? _st.itemBgOver : _st.itemBg);
			paintRipple(p, 0, 0);

			const auto avatarSize = 26;
			const auto avatarX = 12;
			const auto avatarY = (height() - avatarSize) / 2;
			if (!_avatar.isNull()) {
				p.drawImage(
					QRect(avatarX, avatarY, avatarSize, avatarSize),
					_avatar);
			} else {
				p.setPen(Qt::NoPen);
				p.setBrush(_color);
				p.drawEllipse(avatarX, avatarY, avatarSize, avatarSize);
				p.setPen(Qt::white);
				p.setFont(st::semiboldFont);
				p.drawText(
					QRect(avatarX, avatarY, avatarSize, avatarSize),
					Qt::AlignCenter,
					_initial);
			}

			const auto textX = avatarX + avatarSize + 10;
			const auto rightPad = _current ? 32 : 14;
			const auto textW = std::max(0, width() - textX - rightPad);
			p.setFont(_st.itemStyle.font);
			p.setPen(selected ? _st.itemFgOver->c : _st.itemFg->c);
			const auto elided = _st.itemStyle.font->elided(_label, textW);
			p.drawText(
				QRect(textX, 0, textW, height()),
				Qt::AlignVCenter | Qt::AlignLeft,
				elided);

			if (_current) {
				const auto cx = width() - 18.0;
				const auto cy = height() / 2.0;
				QPainterPath check;
				check.moveTo(cx - 5.0, cy + 0.5);
				check.lineTo(cx - 1.5, cy + 4.0);
				check.lineTo(cx + 5.5, cy - 3.5);
				p.setPen(QPen(
					st::windowActiveTextFg->c,
					2.0,
					Qt::SolidLine,
					Qt::RoundCap,
					Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(check);
			}
		}

	private:
		const style::Menu &_st;
		QString _label;
		QImage _avatar;
		QColor _color;
		QString _initial;
		bool _current = false;
	};

	selectorBtn->setClickedCallback([=] {
		if (state->menu) {
			state->menu = nullptr;
			selectorBtn->update();
			return;
		}
		if (state->profiles.empty()) {
			return;
		}
		state->menu.emplace(selectorBtn, st::popupMenuWithIcons);
		for (const auto &prof : state->profiles) {
			const auto profId = prof.id;
			const auto label = prof.subtitle.isEmpty()
				? prof.name
				: (prof.name + u" · "_q + prof.subtitle);
			const auto isCurrent = (profId == state->selectedAccountId);
			const auto menuAvatar = !prof.avatarPath.isEmpty()
				? loadCirclePhoto(prof.avatarPath, 26)
				: prof.avatar;
			state->menu->addAction(base::make_unique_q<ProfileMenuItem>(
				state->menu->menu(),
				st::popupMenuWithIcons.menu,
				label,
				menuAvatar,
				prof.color,
				prof.initial,
				isCurrent,
				[=] {
					if (state->selectedAccountId == profId) {
						return;
					}
					state->selectedAccountId = profId;
					state->updateButtonGeometry();
					state->loadChats();
				}));
		}
		state->menu->setDestroyedCallback([=] {
			if (state->selectorButton) {
				state->selectorButton->update();
			}
		});
		const auto pos = selectorBtn->mapToGlobal(
			QPoint(0, (selectorBtn->height() + 30) / 2 + 4));
		state->menu->popup(pos);
		selectorBtn->update();
	});

	const auto rebuildProfiles = [=](const QJsonArray &accounts) {
		state->profiles.clear();
		for (const auto &val : accounts) {
			const auto obj = val.toObject();
			if (obj.value(u"kind"_q).toString() != u"Configured"_q) {
				continue;
			}
			ProfileEntry p;
			p.id = obj.value(u"id"_q).toInt();
			p.name = obj.value(u"displayName"_q).toString().trimmed();
			if (p.name.isEmpty()) {
				p.name = u"Profile"_q;
			}
			p.subtitle = obj.value(u"privateTag"_q).toString().trimmed();
			p.color = QColor(obj.value(u"color"_q).toString());
			if (!p.color.isValid()) {
				p.color = QColor(0x5A, 0x8F, 0xC7);
			}
			p.initial = p.name.left(1).toUpper();
			p.avatarPath = obj.value(u"profileImage"_q).toString();
			p.avatar = loadCirclePhoto(p.avatarPath, 22);
			state->profiles.push_back(std::move(p));
		}
		state->updateButtonGeometry();
	};

	if (const auto cached = CachedProfiles(); !cached.isEmpty()) {
		rebuildProfiles(cached);
	}
	state->updateButtonGeometry();
	selectorBtn->show();
	selectorBtn->raise();
	box->widthValue() | rpl::on_next([=](int) {
		state->updateButtonGeometry();
	}, selectorBtn->lifetime());

	ListProfiles(crl::guard(box, [=](QJsonArray accounts) {
		rebuildProfiles(accounts);
	}));
}

} // namespace Delta
