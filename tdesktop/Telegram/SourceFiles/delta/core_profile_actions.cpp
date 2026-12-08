/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/core_profile_actions.h"

#include "base/weak_ptr.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_user.h"
#include "delta/delta_bridge.h"
#include "info/info_controller.h"
#include "info/info_memento.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common_session.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QStringList>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Delta {
namespace {

constexpr auto kLiveAccount = 1;

[[nodiscard]] AccountInventoryRequest LiveProfileRpc(std::function<bool()> current) {
	return [current = std::move(current)](QString method, QJsonArray args, DeltaRpc::Callback done) {
		if (!current || !current()) {
			return;
		}
		auto rest = QJsonArray();
		for (auto i = 1; i < args.size(); ++i) {
			rest.append(args.at(i));
		}
		AccountRequest(method, rest, [=](QJsonValue result, QString error) {
			if (!current()) {
				return;
			}
			if (!error.isEmpty()) {
				done({ { u"error"_q, error } });
			} else {
				done({ { u"result"_q, result } });
			}
		});
	};
}

void WatchAccount(not_null<Ui::RpWidget*> widget, const std::shared_ptr<AccountScope> &scope) {
	AccountViewResets() | rpl::on_next([scope](int) {
		scope->invalidate();
	}, widget->lifetime());
}

[[nodiscard]] std::optional<int> SenderContactId(std::uint64_t userId) {
	const auto row = ContactForPeer(userId);
	if (!row || !CoreProfileRealId(row->id)) {
		return std::nullopt;
	}
	return row->id;
}

[[nodiscard]] std::optional<int> ProfileChatId(std::uint64_t userId) {
	if (SenderContactId(userId)) {
		return std::nullopt;
	}
	const auto chat = CoreChatUserId(userId);
	if (!chat || !CoreProfileRealId(*chat)) {
		return std::nullopt;
	}
	return chat;
}

[[nodiscard]] std::optional<int> DirectProfileChatId(std::uint64_t userId) {
	const auto chat = CoreChatUserId(userId);
	if (!chat || !CoreProfileRealId(*chat)) {
		return std::nullopt;
	}
	return chat;
}

[[nodiscard]] QString ContactEncryptionFlags(const CoreProfileContact &contact) {
	auto lines = QStringList();
	lines.push_back(contact.isKeyContact
		? u"Key contact"_q
		: u"Address contact"_q);
	lines.push_back(contact.e2eeAvail
		? u"End-to-end encryption available"_q
		: u"End-to-end encryption is not available"_q);
	return lines.join('\n');
}

struct CoreInfoDetailData {
	QString title;
	QString heading;
	QString body;
	QString copyText;
};

CoreInfoDetailData &PendingCoreInfoDetail() {
	static CoreInfoDetailData storage;
	return storage;
}

class CoreInfoDetail final : public Settings::Section<CoreInfoDetail> {
public:
	CoreInfoDetail(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller)
	, _detail(PendingCoreInfoDetail()) {
		setupContent();
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(_detail.title);
	}

private:
	void setupContent() {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto controller = this->controller();
		const auto side = st::defaultSubsectionTitlePadding.left();
		const auto skip = st::defaultVerticalListSkip;

		Ui::AddSkip(content);
		if (!_detail.heading.isEmpty()) {
			Ui::AddSubsectionTitle(content, rpl::single(_detail.heading));
		}
		const auto label = content->add(
			object_ptr<Ui::FlatLabel>(content, _detail.body, st::boxLabel),
			style::margins(side, skip, side, skip * 2));
		label->setSelectable(true);

		if (!_detail.copyText.isEmpty()) {
			Ui::AddSkip(content);
			Ui::AddDivider(content);
			Ui::AddSkip(content);
			const auto copyBtn = content->add(
				object_ptr<Ui::SettingsButton>(
					content,
					rpl::single(u"Copy"_q),
					st::settingsButton));
			Settings::AddButtonIcon(
				copyBtn,
				st::settingsButton,
				{ &st::menuIconCopy });
			const auto copyText = _detail.copyText;
			const auto weakController = base::make_weak(controller);
			copyBtn->setClickedCallback([=] {
				if (const auto clipboard = QGuiApplication::clipboard()) {
					clipboard->setText(copyText);
				}
				if (weakController) {
					weakController->showToast(u"Copied to clipboard."_q);
				}
			});
		}

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}

	CoreInfoDetailData _detail;
};

void ShowCoreInfoDetailPage(
		not_null<Window::SessionController*> controller,
		CoreInfoDetailData detail) {
	PendingCoreInfoDetail() = std::move(detail);
	controller->showSection(std::make_shared<Info::Memento>(
		Info::Settings::Tag{ controller->session().user() },
		Info::Section(CoreInfoDetail::Id())));
}

void ShowEncryptionBox(
		not_null<Window::SessionController*> controller,
		const std::shared_ptr<AccountScope> &scope,
		std::optional<int> contactId,
		std::optional<int> chatId) {
	const auto current = CaptureAccountGuard();
	const auto present = crl::guard(controller, [=](QString text) {
		if (current && !current()) {
			return;
		}
		ShowCoreInfoDetailPage(controller, CoreInfoDetailData{
			.title = u"Encryption info"_q,
			.heading = u"End-to-End Encryption"_q,
			.body = text,
			.copyText = text,
		});
	});
	ReadCoreEncryptionInfo(
		LiveProfileRpc(current),
		*scope,
		kLiveAccount,
		contactId,
		chatId,
		crl::guard(controller, [=, scope = scope](CoreProfileResult result) {
			if (current && !current()) {
				return;
			}
			if (result.outcome != CoreProfileOutcome::Verified) {
				present(result.error.isEmpty()
					? kCoreEncryptionUnreadable
					: result.error);
				return;
			}
			const auto text = result.text;
			if (!contactId) {
				present(text);
				return;
			}
			ResolveCoreProfileContact(
				LiveProfileRpc(current),
				*scope,
				kLiveAccount,
				contactId,
				std::nullopt,
				crl::guard(controller, [=, scope = scope](CoreProfileResult contact) {
					if (current && !current()) {
						return;
					}
					if (CoreProfileSucceeded(contact)) {
						present(text
							+ u"\n\n"_q
							+ ContactEncryptionFlags(contact.contact));
					} else {
						present(text);
					}
				}));
		}));
}

[[nodiscard]] QStringList ExtractRelaysFromEncryptionInfo(const QString &info) {
	QStringList relays;
	const auto marker = u"\nRelays:"_q;
	auto idx = info.indexOf(marker);
	if (idx < 0 && info.startsWith(u"Relays:"_q)) {
		idx = 0;
	}
	if (idx < 0) {
		return relays;
	}
	const auto tail = info.mid(idx + (idx == 0 ? 7 : marker.size()));
	for (const auto &rawLine : tail.split('\n')) {
		const auto line = rawLine.trimmed();
		if (line.isEmpty()) {
			if (!relays.isEmpty()) {
				break;
			}
			continue;
		}
		if (!relays.contains(line, Qt::CaseInsensitive)) {
			relays.push_back(line);
		}
	}
	return relays;
}

void ShowConnectionBox(
		not_null<Window::SessionController*> controller,
		const std::shared_ptr<AccountScope> &scope,
		std::optional<int> contactId,
		std::optional<int> chatId) {
	const auto current = CaptureAccountGuard();
	const auto present = crl::guard(controller, [=](QString address, QStringList relays) {
		if (current && !current()) {
			return;
		}
		QStringList lines;
		if (!relays.isEmpty()) {
			for (const auto &relay : relays) {
				const auto at = relay.indexOf('@');
				const auto host = (at >= 0) ? relay.mid(at + 1) : QString();
				lines.push_back(host.isEmpty()
					? (u"• "_q + relay)
					: u"• %1 (%2)"_q.arg(host, relay));
			}
		} else if (!address.isEmpty()) {
			const auto at = address.indexOf('@');
			const auto host = (at >= 0) ? address.mid(at + 1) : QString();
			lines.push_back(host.isEmpty()
				? (u"• "_q + address)
				: u"• %1 (%2)"_q.arg(host, address));
		} else {
			lines.push_back(u"No relays available yet."_q);
		}
		const auto copyList = !relays.isEmpty()
			? relays.join('\n')
			: address;
		ShowCoreInfoDetailPage(controller, CoreInfoDetailData{
			.title = u"Connection info"_q,
			.heading = (relays.size() > 1) ? u"Relays"_q : u"Relay"_q,
			.body = lines.join('\n'),
			.copyText = copyList,
		});
	});
	ReadCoreEncryptionInfo(
		LiveProfileRpc(current),
		*scope,
		kLiveAccount,
		contactId,
		chatId,
		crl::guard(controller, [=, scope = scope](CoreProfileResult result) {
			if (current && !current()) {
				return;
			}
			auto relays = (result.outcome == CoreProfileOutcome::Verified)
				? ExtractRelaysFromEncryptionInfo(result.text)
				: QStringList();
			ResolveCoreProfileContact(
				LiveProfileRpc(current),
				*scope,
				kLiveAccount,
				contactId,
				chatId,
				crl::guard(controller, [=, scope = scope, relays = std::move(relays)](CoreProfileResult contact) mutable {
					if (current && !current()) {
						return;
					}
					if (!CoreProfileSucceeded(contact) || contact.contact.id <= 0) {
						present(QString(), std::move(relays));
						return;
					}
					AccountRequest(
						u"get_contact"_q,
						{ contact.contact.id },
						crl::guard(controller, [=, relays = std::move(relays)](QJsonValue value, QString) mutable {
							if (current && !current()) {
								return;
							}
							const auto addr = value.toObject().value(u"address"_q).toString().trimmed();
							if (!addr.isEmpty() && !relays.contains(addr, Qt::CaseInsensitive)) {
								relays.prepend(addr);
							}
							present(addr, std::move(relays));
						}));
				}));
		}));
}

} // namespace

void ShowCoreChatEncryptionInfo(
		Window::SessionController *controller,
		int chat) {
	if (!controller) {
		return;
	}
	if (!OwnsSession(&controller->session()) || !CoreProfileRealId(chat)) {
		controller->showToast(kCoreEncryptionUnavailable);
		return;
	}
	const auto current = CaptureAccountGuard();
	if (!current || !current()) {
		controller->showToast(kCoreEncryptionUnreadable);
		return;
	}
	ShowEncryptionBox(controller, std::make_shared<AccountScope>(), {}, chat);
}

void ShowCorePeerEncryptionInfo(
		Window::SessionController *controller,
		std::uint64_t userId) {
	if (!controller) {
		return;
	}
	if (!OwnsSession(&controller->session())
		|| IsSystemUser(userId)
		|| IsGroup(userId)) {
		controller->showToast(kCoreEncryptionUnavailable);
		return;
	}
	const auto current = CaptureAccountGuard();
	if (!current || !current()) {
		controller->showToast(kCoreEncryptionUnreadable);
		return;
	}
	if (const auto contact = SenderContactId(userId)) {
		ShowEncryptionBox(
			controller,
			std::make_shared<AccountScope>(),
			contact,
			std::nullopt);
		return;
	}
	if (const auto chat = ProfileChatId(userId)) {
		ShowEncryptionBox(
			controller,
			std::make_shared<AccountScope>(),
			std::nullopt,
			chat);
		return;
	}
	controller->showToast(kCoreEncryptionUnavailable);
}

void ShowCorePeerConnectionInfo(
		Window::SessionController *controller,
		std::uint64_t userId) {
	if (!controller) {
		return;
	}
	if (!OwnsSession(&controller->session())
		|| IsSystemUser(userId)
		|| IsGroup(userId)) {
		controller->showToast(kCoreEncryptionUnavailable);
		return;
	}
	const auto current = CaptureAccountGuard();
	if (!current || !current()) {
		controller->showToast(kCoreEncryptionUnreadable);
		return;
	}
	if (const auto contact = SenderContactId(userId)) {
		ShowConnectionBox(
			controller,
			std::make_shared<AccountScope>(),
			contact,
			std::nullopt);
		return;
	}
	if (const auto chat = ProfileChatId(userId)) {
		ShowConnectionBox(
			controller,
			std::make_shared<AccountScope>(),
			std::nullopt,
			chat);
		return;
	}
	controller->showToast(kCoreEncryptionUnavailable);
}

void FillCoreContactNameBox(
		Ui::GenericBox *box,
		Window::SessionController *controller,
		std::uint64_t userId,
		bool) {
	if (!box || !controller) {
		return;
	}
	box->setTitle(rpl::single(kCoreEditNameLabel));
	const auto status = box->addRow(
		object_ptr<Ui::FlatLabel>(box, u"Loading…"_q, st::aboutLabel),
		st::boxRowPadding);
	const auto field = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"Name"_q)));
	field->hide();
	const auto scope = std::make_shared<AccountScope>();
	const auto current = CaptureAccountGuard();
	const auto busy = std::make_shared<bool>(false);
	const auto contactId = std::make_shared<int>(0);
	WatchAccount(box, scope);
	if (!OwnsSession(&controller->session())
		|| IsSystemUser(userId)
		|| IsGroup(userId)
		|| !current
		|| !current()) {
		status->setText(kCoreProfileUnavailable);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		return;
	}
	const auto save = [=] {
		if (*busy || *contactId <= 9 || (current && !current())) {
			return;
		}
		const auto name = field->getLastText().trimmed();
		*busy = true;
		status->setText(u"Saving…"_q);
		ChangeCoreContactName(
			LiveProfileRpc(current),
			*scope,
			kLiveAccount,
			*contactId,
			name,
			[=](CoreProfileResult result) {
				*busy = false;
				if (current && !current()) {
					return;
				}
				if (result.outcome == CoreProfileOutcome::Verified) {
					box->closeBox();
					return;
				}
				status->setText(result.error.isEmpty()
					? kCoreProfileUnverified
					: result.error);
			});
	};
	box->addButton(tr::lng_box_done(), save);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	ResolveCoreProfileContact(
		LiveProfileRpc(current),
		*scope,
		kLiveAccount,
		SenderContactId(userId),
		ProfileChatId(userId),
		[=](CoreProfileResult result) {
			if (current && !current()) {
				return;
			}
			if (!CoreProfileSucceeded(result) || !CoreProfileRealId(result.contactId)) {
				status->setText(result.error.isEmpty()
					? kCoreProfileUnavailable
					: result.error);
				return;
			}
			*contactId = result.contactId;
			field->setText(result.contact.name);
			field->show();
			status->setText(ContactEncryptionFlags(result.contact));
			box->setFocusCallback([=] { field->setFocusFast(); });
			field->submits() | rpl::on_next(save, field->lifetime());
		});
}

void ShowCoreContactNameBox(
		Window::SessionController *controller,
		std::uint64_t userId,
		bool adding) {
	if (!controller) {
		return;
	}
	if (!OwnsSession(&controller->session())) {
		controller->showToast(kCoreProfileUnavailable);
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		FillCoreContactNameBox(box, controller, userId, adding);
	}));
}

void ShowCoreContactDeleteBox(
		Window::SessionController *controller,
		std::uint64_t userId) {
	if (!controller) {
		return;
	}
	if (!OwnsSession(&controller->session())
		|| IsSystemUser(userId)
		|| IsGroup(userId)) {
		controller->showToast(kCoreProfileUnavailable);
		return;
	}
	const auto current = CaptureAccountGuard();
	if (!current || !current()) {
		controller->showToast(kCoreProfileUnreadable);
		return;
	}
	const auto scope = std::make_shared<AccountScope>();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(tr::lng_info_delete_contact(tr::now)));
		const auto status = box->addRow(
			object_ptr<Ui::FlatLabel>(box, u"Loading…"_q, st::aboutLabel),
			st::boxRowPadding);
		const auto check = box->addRow(
			object_ptr<Ui::Checkbox>(
				box,
				u"Also delete chat and its messages"_q,
				false,
				st::defaultCheckbox),
			st::boxRowPadding);
		check->hide();
		const auto busy = std::make_shared<bool>(false);
		const auto contactId = std::make_shared<int>(0);
		const auto reviewedChat = std::make_shared<int>(
			DirectProfileChatId(userId).value_or(0));
		WatchAccount(box, scope);
		const auto weak = base::make_weak(box);
		box->addButton(tr::lng_box_delete(), [=] {
			if (*busy || *contactId <= 9 || (current && !current())) {
				return;
			}
			*busy = true;
			status->setText(u"Deleting…"_q);
			const auto chat = CoreProfileRealId(*reviewedChat)
				? std::optional<int>(*reviewedChat)
				: std::nullopt;
			DeleteCoreProfileContact(
				LiveProfileRpc(current),
				*scope,
				kLiveAccount,
				*contactId,
				[=](CoreProfileResult result) {
					*busy = false;
					if (!weak || (current && !current())) {
						return;
					}
					if (CoreProfileSucceeded(result)) {
						const auto peer = controller->activeChatCurrent().peer();
						const auto activeChat = peer
							? CoreChatUserId(peerToUser(peer->id).bare)
							: std::nullopt;
						box->closeBox();
						if (CoreProfileShouldUnselectChat(
								result,
								kLiveAccount,
								kLiveAccount,
								activeChat)) {
							controller->showBackFromStack();
						}
						return;
					}
					status->setText(result.error.isEmpty()
						? kCoreProfileUnverified
						: result.error);
				},
				check->checked(),
				chat);
		}, st::attentionBoxButton);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		ResolveCoreProfileContact(
			LiveProfileRpc(current),
			*scope,
			kLiveAccount,
			SenderContactId(userId),
			ProfileChatId(userId),
			[=](CoreProfileResult result) {
				if (!weak || (current && !current())) {
					return;
				}
				if (!CoreProfileSucceeded(result) || !CoreProfileRealId(result.contactId)) {
					status->setText(result.error.isEmpty()
						? kCoreProfileUnavailable
						: result.error);
					return;
				}
				*contactId = result.contactId;
				if (CoreProfileRealId(result.chatId)) {
					*reviewedChat = result.chatId;
				}
				const auto shown = result.contact.displayName.isEmpty()
					? result.contact.name
					: result.contact.displayName;
				status->setText(tr::lng_sure_delete_contact(
					tr::now,
					lt_contact,
					shown));
				check->show();
			});
	}));
}

} // namespace Delta
