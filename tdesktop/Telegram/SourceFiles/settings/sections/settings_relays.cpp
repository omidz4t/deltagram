/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "settings/sections/settings_relays.h"

#include "delta/account_backend.h"
#include "delta/delta_boxes.h"
#include "delta/delta_bridge.h"

#include "lang/lang_keys.h"
#include "settings/sections/settings_main.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QVector>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>

namespace Settings {
namespace {

using namespace Builder;

QJsonArray &CachedRelaysStorage() {
	static QJsonArray storage;
	return storage;
}

struct PendingRelayEdit {
	QJsonObject transport;
	Fn<void()> refreshed;
};

PendingRelayEdit &PendingRelayStorage() {
	static PendingRelayEdit storage;
	return storage;
}

class RelayEditor final : public Section<RelayEditor> {
public:
	RelayEditor(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

class Relays final : public Section<Relays> {
public:
	Relays(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

Relays::Relays(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> Relays::title() {
	return rpl::single(u"Relays"_q);
}

void Relays::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto controller = this->controller();
	const auto session = &controller->session();

	if (!Delta::UsesCoreBackend(session) || !Delta::OwnsSession(session)) {
		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Relays are available for Delta Chat profiles."_q));
		Ui::ResizeFitChild(this, content);
		return;
	}

	const auto current = Delta::CaptureAccountGuard();
	const auto window = base::make_weak(controller);

	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Configured Relays"_q));

	const auto list = content->add(object_ptr<Ui::VerticalLayout>(content));
	const auto status = content->add(
		object_ptr<Ui::FlatLabel>(
			content,
			u"Loading relays…"_q,
			st::boxDividerLabel),
		st::defaultBoxDividerLabelPadding);
	status->setSelectable(true);

	Ui::AddDivider(content);
	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Add Relay"_q));

	const auto side = st::defaultSubsectionTitlePadding.left();
	const auto skip = st::defaultVerticalListSkip;
	const auto field = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Paste a relay QR code or dclogin: link"_q)),
		style::margins(side, skip, side, skip));

	const auto addStatus = content->add(
		object_ptr<Ui::FlatLabel>(
			content,
			QString(),
			st::boxDividerLabel),
		style::margins(side, 0, side, skip));
	addStatus->setSelectable(true);

	const auto addButton = content->add(
		object_ptr<Ui::RoundButton>(
			content,
			rpl::single(u"Add Relay"_q),
			st::defaultActiveButton),
		style::margins(side, 0, side, skip));
	addButton->setFullWidth(0);

	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"Messages are sent and received through these relays. Click any relay to edit its server settings or remove it."_q));

	const auto rows = list->lifetime().make_state<QVector<QPointer<Ui::RpWidget>>>();
	const auto weakContent = base::make_weak(content);
	const auto reload = std::make_shared<Fn<void()>>();

	const auto renderList = [=](const QJsonArray &transports, const QString &error) {
		if (!weakContent
			|| !window
			|| (current && !current())
			|| !Delta::OwnsSession(session)) {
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
			content->resizeToWidth(content->width());
			return;
		}
		CachedRelaysStorage() = transports;
		if (transports.isEmpty()) {
			status->setText(u"No relays configured yet. Paste a relay QR code below to add one."_q);
		} else {
			const auto count = transports.size();
			status->setText((count == 1)
				? u"1 relay configured."_q
				: u"%1 relays configured."_q.arg(count));
		}
		for (const auto &value : transports) {
			const auto transport = value.toObject();
			const auto addr = transport.value(u"addr"_q).toString();
			const auto button = list->add(
				object_ptr<Ui::SettingsButton>(
					list,
					rpl::single(addr),
					st::settingsButton));
			AddButtonIcon(button, st::settingsButton, { &st::menuIconNetwork });
			rows->push_back(button);
			const auto openEditor = [=] {
				if (!window
					|| (current && !current())
					|| !Delta::OwnsSession(session)) {
					return;
				}
				PendingRelayStorage() = PendingRelayEdit{
					.transport = transport,
					.refreshed = [=] {
						if (weakContent
							&& window
							&& (!current || current())
							&& Delta::OwnsSession(session)) {
							(*reload)();
						}
					},
				};
				showOtherMethod()(RelayEditor::Id());
			};
			button->setClickedCallback(openEditor);
			const auto menu = button->lifetime().make_state<
				base::unique_qptr<Ui::PopupMenu>>();
			button->events(
			) | rpl::filter([](not_null<QEvent*> e) {
				return e->type() == QEvent::ContextMenu;
			}) | rpl::on_next([=](not_null<QEvent*> e) {
				*menu = base::make_unique_q<Ui::PopupMenu>(
					button,
					st::popupMenuWithIcons);
				(*menu)->addAction(u"Edit Relay"_q, openEditor, &st::menuIconEdit);
				(*menu)->addAction(u"Copy Address"_q, [=] {
					if (const auto clipboard = QGuiApplication::clipboard()) {
						clipboard->setText(addr);
					}
					if (window) {
						window->showToast(u"Relay address copied to clipboard."_q);
					}
				}, &st::menuIconCopy);
				(*menu)->addSeparator();
				(*menu)->addAction(u"Delete Relay"_q, [=] {
					if (!window
						|| (current && !current())
						|| !Delta::OwnsSession(session)) {
						return;
					}
					Delta::DeleteTransport(addr, [=](QString error) {
						if (!weakContent
							|| !window
							|| (current && !current())
							|| !Delta::OwnsSession(session)) {
							return;
						}
						if (!error.isEmpty()) {
							window->showToast(error);
							return;
						}
						window->showToast(u"Relay deleted."_q);
						(*reload)();
					});
				}, &st::menuIconDelete);
				(*menu)->popup(QCursor::pos());
				e->accept();
			}, button->lifetime());
		}
		list->resizeToWidth(list->width());
		content->resizeToWidth(content->width());
	};

	*reload = [=] {
		Delta::ListTransports(session, [=](QJsonArray transports, QString error) {
			renderList(transports, error);
		});
	};

	if (!CachedRelaysStorage().isEmpty()) {
		renderList(CachedRelaysStorage(), QString());
	}

	const auto submitAdd = [=] {
		const auto qr = field->getLastText().trimmed();
		if (qr.isEmpty()) {
			field->showError();
			return;
		}
		if (!window
			|| (current && !current())
			|| !Delta::OwnsSession(session)) {
			return;
		}
		addStatus->setText(u"Adding relay…"_q);
		Delta::AddTransportFromQr(qr, [=](QString error) {
			if (!weakContent
				|| !window
				|| (current && !current())
				|| !Delta::OwnsSession(session)) {
				return;
			}
			if (!error.isEmpty()) {
				addStatus->setText(error);
				return;
			}
			addStatus->setText(u"Relay added."_q);
			field->setText(QString());
			(*reload)();
		});
	};

	addButton->setClickedCallback(submitAdd);
	field->submits() | rpl::on_next(submitAdd, field->lifetime());

	(*reload)();

	Ui::ResizeFitChild(this, content);
}

RelayEditor::RelayEditor(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> RelayEditor::title() {
	return rpl::single(u"Edit Relay"_q);
}

void RelayEditor::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto controller = this->controller();
	const auto session = &controller->session();
	const auto transport = PendingRelayStorage().transport;
	const auto refreshed = PendingRelayStorage().refreshed;
	const auto addr = transport.value(u"addr"_q).toString();
	const auto current = Delta::CaptureAccountGuard();
	const auto window = base::make_weak(controller);
	const auto weakContent = base::make_weak(content);

	const auto asText = [](const QJsonValue &value) {
		return value.isDouble()
			? QString::number(value.toInt())
			: value.toString();
	};

	const auto side = st::defaultSubsectionTitlePadding.left();
	const auto skip = st::defaultVerticalListSkip;
	const auto fieldPad = style::margins(side, 0, side, skip * 2);

	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Relay Account"_q));

	const auto email = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Email Address"_q),
			addr),
		fieldPad);
	const auto password = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Existing Password"_q),
			asText(transport.value(u"password"_q))),
		fieldPad);

	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"This login is for advanced users. Do not use an address you're using in another app."_q));
	Ui::AddSkip(content);

	const auto more = content->add(
		object_ptr<Ui::SettingsButton>(
			content,
			rpl::single(u"More Options"_q),
			st::settingsButtonNoIcon));
	const auto advanced = content->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			content,
			object_ptr<Ui::VerticalLayout>(content)));
	advanced->hide(anim::type::instant);
	const auto inner = advanced->entity();
	const auto addField = [=](const QString &placeholder, const QString &key) {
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
	const auto imapUser = addField(u"IMAP login"_q, u"imapUser"_q);
	const auto imapServer = addField(u"IMAP server"_q, u"imapServer"_q);
	const auto imapPort = addField(u"IMAP port"_q, u"imapPort"_q);
	const auto imapSecurity = addField(u"IMAP security"_q, u"imapSecurity"_q);

	Ui::AddSkip(inner);
	Ui::AddDivider(inner);
	Ui::AddSkip(inner);
	Ui::AddSubsectionTitle(inner, rpl::single(u"Outbox"_q));
	const auto smtpUser = addField(u"SMTP login"_q, u"smtpUser"_q);
	const auto smtpPassword = addField(u"SMTP password"_q, u"smtpPassword"_q);
	const auto smtpServer = addField(u"SMTP server"_q, u"smtpServer"_q);
	const auto smtpPort = addField(u"SMTP port"_q, u"smtpPort"_q);
	const auto smtpSecurity = addField(u"SMTP security"_q, u"smtpSecurity"_q);
	Ui::AddSkip(inner);

	more->setClickedCallback([=] {
		advanced->toggle(!advanced->toggled(), anim::type::normal);
	});

	const auto statusWrap = content->add(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			content,
			object_ptr<Ui::FlatLabel>(
				content,
				QString(),
				st::boxDividerLabel),
			style::margins(side, skip, side, skip)));
	statusWrap->hide(anim::type::instant);
	const auto status = statusWrap->entity();
	status->setSelectable(true);
	const auto setStatus = [=](const QString &text) {
		status->setText(text);
		statusWrap->toggle(!text.isEmpty(), anim::type::normal);
	};

	Ui::AddSkip(content);
	const auto saveBtn = content->add(
		object_ptr<Ui::RoundButton>(
			content,
			rpl::single(u"Log In"_q),
			st::defaultActiveButton),
		style::margins(side, skip, side, skip));
	saveBtn->setFullWidth(0);

	saveBtn->setClickedCallback([=] {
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
			|| !Delta::OwnsSession(session)) {
			return;
		}
		setStatus(u"Saving…"_q);
		Delta::UpdateTransport(next, [=](QString error) {
			if (!weakContent
				|| !window
				|| (current && !current())
				|| !Delta::OwnsSession(session)) {
				return;
			}
			if (!error.isEmpty()) {
				setStatus(error);
				return;
			}
			if (refreshed) {
				refreshed();
			}
			controller->showBackFromStack();
		});
	});

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);

	const auto delBtn = content->add(
		object_ptr<Ui::SettingsButton>(
			content,
			rpl::single(u"Delete Relay"_q),
			st::settingsAttentionButtonWithIcon));
	AddButtonIcon(delBtn, st::settingsAttentionButtonWithIcon, { &st::menuIconDelete });
	delBtn->setClickedCallback([=] {
		if (!window
			|| (current && !current())
			|| !Delta::OwnsSession(session)) {
			return;
		}
		setStatus(u"Deleting…"_q);
		Delta::DeleteTransport(addr, [=](QString error) {
			if (!weakContent
				|| !window
				|| (current && !current())
				|| !Delta::OwnsSession(session)) {
				return;
			}
			if (!error.isEmpty()) {
				setStatus(error);
				return;
			}
			if (refreshed) {
				refreshed();
			}
			controller->showBackFromStack();
		});
	});

	Ui::AddSkip(content);
	Ui::ResizeFitChild(this, content);
}

const auto kEditorMeta = BuildHelper({
	.id = RelayEditor::Id(),
	.parentId = Relays::Id(),
	.title = &tr::lng_settings_connection_type,
	.icon = &st::menuIconNetwork,
	.available = [](not_null<::Main::Session*> session) {
		return Delta::UsesCoreBackend(session);
	},
}, [](SectionBuilder &) {});

const auto kMeta = BuildHelper({
	.id = Relays::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_connection_type,
	.icon = &st::menuIconNetwork,
	.available = [](not_null<::Main::Session*> session) {
		return Delta::UsesCoreBackend(session);
	},
}, [](SectionBuilder &builder) {
	builder.add(nullptr, [] {
		return SearchEntry{
			.id = u"relays/configured"_q,
			.title = u"Relays"_q,
			.keywords = { u"relays"_q, u"transports"_q, u"server"_q, u"chatmail"_q, u"imap"_q, u"smtp"_q },
		};
	});
});

} // namespace

Type RelaysId() {
	return Relays::Id();
}

void SetCachedRelays(const QJsonArray &transports) {
	CachedRelaysStorage() = transports;
}

} // namespace Settings
