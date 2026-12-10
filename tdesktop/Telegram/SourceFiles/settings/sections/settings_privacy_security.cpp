/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_privacy_security.h"

#include "delta/account_backend.h"
#include "delta/delta_bridge.h"
#include "delta/delta_calls.h"

#include "settings/settings_common_session.h"

#include "api/api_authorizations.h"
#include "api/api_blocked_peers.h"
#include "api/api_cloud_password.h"
#include "api/api_global_privacy.h"
#include "api/api_self_destruct.h"
#include "api/api_sensitive_content.h"
#include "api/api_websites.h"
#include "apiwrap.h"
#include "base/system_unlock.h"
#include "base/timer_rpl.h"
#include "boxes/edit_privacy_box.h"
#include "boxes/passcode_box.h"
#include "boxes/self_destruction_box.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/core_cloud_password.h"
#include "core/core_settings.h"
#include "core/update_checker.h"
#include "data/components/passkeys.h"
#include "data/components/top_peers.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer_values.h"
#include "data/data_session.h"
#include "history/view/media/history_view_media_common.h"
#include "ui/chat/chat_style.h"
#include "lang/lang_keys.h"
#include "main/main_app_config.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "platform/platform_webauthn.h"
#include "settings/settings_builder.h"
#include "settings/cloud_password/settings_cloud_password_email_confirm.h"
#include "settings/cloud_password/settings_cloud_password_input.h"
#include "settings/cloud_password/settings_cloud_password_start.h"
#include "settings/sections/settings_main.h"
#include "settings/sections/settings_active_sessions.h"
#include "settings/sections/settings_blocked_peers.h"
#include "settings/sections/settings_global_ttl.h"
#include "settings/sections/settings_local_passcode.h"
#include "settings/sections/settings_passkeys.h"
#include "settings/sections/settings_premium.h"
#include "settings/settings_privacy_controllers.h"
#include "settings/sections/settings_websites.h"
#include "storage/storage_domain.h"
#include "ui/boxes/confirm_box.h"
#include "ui/effects/premium_graphics.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rect.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_dialogs.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainterPath>
#include <QtSvg/QSvgRenderer>

namespace Settings {
namespace {

constexpr auto kUpdateTimeout = 60 * crl::time(1000);

using Privacy = Api::UserPrivacy;

QString PrivacyBase(Privacy::Key key, const Privacy::Rule &rule) {
	using Key = Privacy::Key;
	using Option = Privacy::Option;
	switch (key) {
	case Key::CallsPeer2Peer:
		switch (rule.option) {
		case Option::Everyone:
			return tr::lng_edit_privacy_calls_p2p_everyone(tr::now);
		case Option::Contacts:
			return tr::lng_edit_privacy_calls_p2p_contacts(tr::now);
		case Option::Nobody:
			return tr::lng_edit_privacy_calls_p2p_nobody(tr::now);
		}
		[[fallthrough]];
	default:
		switch (rule.option) {
		case Option::Everyone:
			return rule.never.miniapps
				? tr::lng_edit_privacy_no_miniapps(tr::now)
				: tr::lng_edit_privacy_everyone(tr::now);
		case Option::Contacts:
			return rule.always.premiums
				? tr::lng_edit_privacy_contacts_and_premium(tr::now)
				: rule.always.miniapps
				? tr::lng_edit_privacy_contacts_and_miniapps(tr::now)
				: tr::lng_edit_privacy_contacts(tr::now);
		case Option::CloseFriends:
			return tr::lng_edit_privacy_close_friends(tr::now);
		case Option::Nobody:
			return rule.always.premiums
				? tr::lng_edit_privacy_premium(tr::now)
				: rule.always.miniapps
				? tr::lng_edit_privacy_miniapps(tr::now)
				: tr::lng_edit_privacy_nobody(tr::now);
		}
		Unexpected("Value in Privacy::Option.");
	}
}

rpl::producer<QString> PrivacyString(
		not_null<::Main::Session*> session,
		Privacy::Key key) {
	session->api().userPrivacy().reload(key);
	return session->api().userPrivacy().value(
		key
	) | rpl::map([=](const Privacy::Rule &value) {
		auto add = QStringList();
		if (const auto never = ExceptionUsersCount(value.never.peers)) {
			add.push_back("-" + QString::number(never));
		}
		if (const auto always = ExceptionUsersCount(value.always.peers)) {
			add.push_back("+" + QString::number(always));
		}
		if (!add.isEmpty()) {
			return PrivacyBase(key, value)
				+ " (" + add.join(", ") + ")";
		} else {
			return PrivacyBase(key, value);
		}
	});
}

void ClearPaymentInfoBoxBuilder(
		not_null<Ui::GenericBox*> box,
		not_null<::Main::Session*> session) {
	box->setTitle(tr::lng_clear_payment_info_title());

	const auto checkboxPadding = style::margins(
		st::boxRowPadding.left(),
		st::boxRowPadding.left(),
		st::boxRowPadding.right(),
		st::boxRowPadding.bottom());
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		tr::lng_clear_payment_info_sure(),
		st::boxLabel));
	const auto shipping = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::lng_clear_payment_info_shipping(tr::now),
			true,
			st::defaultBoxCheckbox),
		checkboxPadding);
	const auto payment = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::lng_clear_payment_info_payment(tr::now),
			true,
			st::defaultBoxCheckbox),
		checkboxPadding);

	using Flags = MTPpayments_ClearSavedInfo::Flags;
	const auto flags = box->lifetime().make_state<Flags>();

	box->addButton(tr::lng_clear_payment_info_clear(), [=] {
		using Flag = Flags::Enum;
		*flags = (shipping->checked() ? Flag::f_info : Flag(0))
			| (payment->checked() ? Flag::f_credentials : Flag(0));
		delete label;
		delete shipping;
		delete payment;
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_clear_payment_info_confirm(),
			st::boxLabel));
		box->clearButtons();
		box->addButton(tr::lng_clear_payment_info_clear(), [=] {
			session->api().request(MTPpayments_ClearSavedInfo(
				MTP_flags(*flags)
			)).send();
			box->closeBox();
		}, st::attentionBoxButton);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}, st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace

rpl::producer<QString> PrivacyButtonLabel(
		not_null<::Main::Session*> session,
		Privacy::Key key) {
	return PrivacyString(session, key);
}

void AddPrivacyPremiumStar(
		not_null<Ui::SettingsButton*> button,
		not_null<::Main::Session*> session,
		rpl::producer<QString> label,
		const QMargins &padding) {
	const auto badge = Ui::CreateChild<Ui::RpWidget>(button.get());
	badge->showOn(Data::AmPremiumValue(session));
	const auto sampleLeft = st::settingsColorSamplePadding.left();
	const auto badgeLeft = padding.left() + sampleLeft;

	const auto factor = style::DevicePixelRatio();
	const auto size = Size(st::settingsButtonNoIcon.style.font->ascent);
	auto starImage = QImage(
		size * factor,
		QImage::Format_ARGB32_Premultiplied);
	starImage.setDevicePixelRatio(factor);
	starImage.fill(Qt::transparent);
	{
		auto p = QPainter(&starImage);
		auto star = QSvgRenderer(
			Ui::Premium::ColorizedSvg(Ui::Premium::ButtonGradientStops()));
		star.render(&p, Rect(size));
	}

	badge->resize(starImage.size() / style::DevicePixelRatio());
	badge->paintRequest(
	) | rpl::on_next([=, star = std::move(starImage)] {
		auto p = QPainter(badge);
		p.drawImage(0, 0, star);
	}, badge->lifetime());

	rpl::combine(
		button->sizeValue(),
		std::move(label)
	) | rpl::on_next([=](const QSize &s, const QString &) {
		if (s.isNull()) {
			return;
		}
		badge->moveToLeft(
			button->fullTextWidth() + badgeLeft,
			(s.height() - badge->height()) / 2);
	}, badge->lifetime());
}

object_ptr<Ui::BoxContent> ClearPaymentInfoBox(not_null<::Main::Session*> session) {
	return Box(ClearPaymentInfoBoxBuilder, session);
}

void SetupSensitiveContent(
		not_null<Window::SessionController*> controller,
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<> updateTrigger,
		HighlightRegistry *highlights) {
	using namespace rpl::mappers;

	const auto wrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	const auto inner = wrap->entity();

	Ui::AddSkip(inner);
	Ui::AddSubsectionTitle(inner, tr::lng_settings_sensitive_title());

	const auto show = controller->uiShow();
	const auto session = &controller->session();
	const auto disable = inner->lifetime().make_state<rpl::event_stream<>>();

	std::move(
		updateTrigger
	) | rpl::on_next([=] {
		session->api().sensitiveContent().reload();
	}, container->lifetime());
	const auto button = inner->add(object_ptr<Button>(
		inner,
		tr::lng_settings_sensitive_disable_filtering(),
		st::settingsButtonNoIcon));
	button->toggleOn(rpl::merge(
		session->api().sensitiveContent().enabled(),
		disable->events() | rpl::map_to(false)
	))->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return toggled != session->api().sensitiveContent().enabledCurrent();
	}) | rpl::on_next([=](bool toggled) {
		if (toggled && session->appConfig().ageVerifyNeeded()) {
			disable->fire({});

			HistoryView::ShowAgeVerificationRequired(
				show,
				session,
				[] {});
		} else {
			session->api().sensitiveContent().update(toggled);
		}
	}, container->lifetime());

	if (highlights) {
		highlights->push_back({ u"chat/show-18-content"_q, { button } });
	}

	Ui::AddSkip(inner);
	Ui::AddDividerText(inner, tr::lng_settings_sensitive_about());

	wrap->toggleOn(session->api().sensitiveContent().canChange());
}

int ExceptionUsersCount(const std::vector<not_null<PeerData*>> &exceptions) {
	const auto add = [](int already, not_null<PeerData*> peer) {
		if (const auto chat = peer->asChat()) {
			return already + chat->count;
		} else if (const auto channel = peer->asChannel()) {
			return already + channel->membersCount();
		}
		return already + 1;
	};
	return ranges::accumulate(exceptions, 0, add);
}

bool CheckEditCloudPassword(not_null<::Main::Session*> session) {
	const auto current = session->api().cloudPassword().stateCurrent();
	Assert(current.has_value());

	return !current->outdatedClient;
}

object_ptr<Ui::BoxContent> EditCloudPasswordBox(not_null<::Main::Session*> session) {
	const auto current = session->api().cloudPassword().stateCurrent();
	Assert(current.has_value());

	auto result = Box<PasscodeBox>(
		session,
		PasscodeBox::CloudFields::From(*current));
	const auto box = result.data();

	rpl::merge(
		box->newPasswordSet() | rpl::to_empty,
		box->passwordReloadNeeded()
	) | rpl::on_next([=] {
		session->api().cloudPassword().reload();
	}, box->lifetime());

	box->clearUnconfirmedPassword(
	) | rpl::on_next([=] {
		session->api().cloudPassword().clearUnconfirmedPassword();
	}, box->lifetime());

	return result;
}

void OpenFileConfirmationsBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(tr::lng_settings_file_confirmations());

	const auto settings = &Core::App().settings();
	const auto &list = settings->noWarningExtensions();
	const auto text = QStringList(begin(list), end(list)).join(' ');
	const auto layout = box->verticalLayout();
	const auto extensions = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			tr::lng_settings_edit_extensions(),
			TextWithTags{ text }),
		st::boxRowPadding + QMargins(0, 0, 0, st::settingsPrivacySkip));
	extensions->setInputMethodHints(Qt::ImhLatinOnly
		| Qt::ImhNoAutoUppercase
		| Qt::ImhNoPredictiveText);
	Ui::AddDividerText(layout, tr::lng_settings_edit_extensions_about());
	Ui::AddSkip(layout);
	const auto ip = layout->add(object_ptr<Ui::SettingsButton>(
		box,
		tr::lng_settings_edit_ip_confirm(),
		st::settingsButtonNoIcon
	))->toggleOn(rpl::single(settings->ipRevealWarning()));
	Ui::AddSkip(layout);
	Ui::AddDividerText(layout, tr::lng_settings_edit_ip_confirm_about());

	box->setFocusCallback([=] {
		extensions->setFocusFast();
	});

	box->addButton(tr::lng_settings_save(), [=] {
		const auto extensionsList = extensions->getLastText()
			.mid(0, 10240)
			.split(' ', Qt::SkipEmptyParts)
			.mid(0, 1024);
		auto extensionsSet = base::flat_set<QString>(
			extensionsList.begin(),
			extensionsList.end());
		const auto ipRevealWarning = ip->toggled();
		if (extensionsSet != settings->noWarningExtensions()
			|| ipRevealWarning != settings->ipRevealWarning()) {
			settings->setNoWarningExtensions(std::move(extensionsSet));
			settings->setIpRevealWarning(ipRevealWarning);
			Core::App().saveSettingsDelayed();
		}
		box->closeBox();

	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void RemoveCloudPassword(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto current = session->api().cloudPassword().stateCurrent();
	Assert(current.has_value());

	if (!current->hasPassword) {
		session->api().cloudPassword().clearUnconfirmedPassword();
		return;
	}
	auto fields = PasscodeBox::CloudFields::From(*current);
	fields.turningOff = true;
	auto box = Box<PasscodeBox>(session, fields);

	rpl::merge(
		box->newPasswordSet() | rpl::to_empty,
		box->passwordReloadNeeded()
	) | rpl::on_next([=] {
		session->api().cloudPassword().reload();
	}, box->lifetime());

	box->clearUnconfirmedPassword(
	) | rpl::on_next([=] {
		session->api().cloudPassword().clearUnconfirmedPassword();
	}, box->lifetime());

	controller->show(std::move(box));
}

object_ptr<Ui::BoxContent> CloudPasswordAppOutdatedBox() {
	const auto callback = [=](Fn<void()> &&close) {
		Core::UpdateApplication();
		close();
	};
	return Ui::MakeConfirmBox({
		.text = tr::lng_passport_app_out_of_date(),
		.confirmed = callback,
		.confirmText = tr::lng_menu_update(),
	});
}

not_null<Ui::SettingsButton*> AddPrivacyButton(
		not_null<Window::SessionController*> controller,
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QString> label,
		IconDescriptor &&descriptor,
		Privacy::Key key,
		Fn<std::unique_ptr<EditPrivacyController>()> controllerFactory,
		const style::SettingsButton *stOverride) {
	const auto shower = Ui::CreateChild<rpl::lifetime>(container.get());
	const auto session = &controller->session();
	const auto button = AddButtonWithLabel(
		container,
		std::move(label),
		PrivacyString(session, key),
		stOverride ? *stOverride : st::settingsButtonNoIcon,
		std::move(descriptor));
	button->addClickHandler([=] {
		*shower = session->api().userPrivacy().value(
			key
		) | rpl::take(
			1
		) | rpl::on_next(crl::guard(controller, [=](
				const Privacy::Rule &value) {
			controller->show(Box<EditPrivacyBox>(
				controller,
				controllerFactory(),
				value));
		}));
	});
	return button;
}

void SetupArchiveAndMute(
		not_null<Window::SessionController*> controller,
		not_null<Ui::VerticalLayout*> container,
		HighlightRegistry *highlights) {
	using namespace rpl::mappers;

	const auto wrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	const auto inner = wrap->entity();

	Ui::AddSkip(inner);
	Ui::AddSubsectionTitle(inner, tr::lng_settings_new_unknown());

	const auto session = &controller->session();

	const auto privacy = &session->api().globalPrivacy();
	privacy->reload();
	const auto button = inner->add(object_ptr<Button>(
		inner,
		tr::lng_settings_auto_archive(),
		st::settingsButtonNoIcon
	));
	button->toggleOn(
		privacy->archiveAndMute()
	)->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return toggled != privacy->archiveAndMuteCurrent();
	}) | rpl::on_next([=](bool toggled) {
		privacy->updateArchiveAndMute(toggled);
	}, container->lifetime());

	if (highlights) {
		highlights->push_back({ u"privacy/archive_and_mute"_q, { button } });
	}

	Ui::AddSkip(inner);
	Ui::AddDividerText(inner, tr::lng_settings_auto_archive_about());

	auto shown = rpl::single(
		false
	) | rpl::then(session->api().globalPrivacy().showArchiveAndMute(
	) | rpl::filter(_1) | rpl::take(1));
	auto premium = Data::AmPremiumValue(&controller->session());

	using namespace rpl::mappers;
	wrap->toggleOn(rpl::combine(
		std::move(shown),
		std::move(premium),
		_1 || _2));
}

namespace {

using namespace Builder;

void BuildSecuritySection(
		SectionBuilder &builder,
		rpl::producer<> updateTrigger) {
	const auto controller = builder.controller();
	const auto showOther = builder.showOther();
	const auto session = builder.session();

	builder.addSkip(st::settingsPrivacySkip);
	builder.addSubsectionTitle({
		.id = u"security/section"_q,
		.title = tr::lng_settings_security(),
		.keywords = { u"security"_q, u"password"_q, u"passcode"_q },
	});

	if (Delta::UsesTelegramBackend(session)) {
		using State = Core::CloudPasswordState;
		enum class PasswordState {
			Loading,
			On,
			Off,
			Unconfirmed,
		};
		auto passwordState = rpl::single(
			PasswordState::Loading
		) | rpl::then(session->api().cloudPassword().state(
		) | rpl::map([](const State &state) {
			return (!state.unconfirmedPattern.isEmpty())
				? PasswordState::Unconfirmed
				: state.hasPassword
				? PasswordState::On
				: PasswordState::Off;
		})) | rpl::distinct_until_changed();
		auto cloudLabel = rpl::duplicate(
			passwordState
		) | rpl::map([=](PasswordState state) {
			return (state == PasswordState::Loading)
				? tr::lng_profile_loading(tr::now)
				: (state == PasswordState::On)
				? tr::lng_settings_cloud_password_on(tr::now)
				: tr::lng_settings_cloud_password_off(tr::now);
		});
		builder.addButton({
			.id = u"security/cloud_password"_q,
			.title = tr::lng_settings_cloud_password_start_title(),
			.icon = { &st::menuIconPermissions },
			.label = std::move(cloudLabel),
			.onClick = [=] {
				const auto current = session->api().cloudPassword().stateCurrent();
				if (!current) {
					return;
				} else if (!current->unconfirmedPattern.isEmpty()) {
					showOther(CloudPasswordEmailConfirmId());
				} else if (current->hasPassword) {
					showOther(CloudPasswordInputId());
				} else {
					showOther(CloudPasswordStartId());
				}
			},
			.keywords = { u"password"_q, u"cloud"_q, u"2fa"_q },
		});
		builder.add([controller, session](const WidgetContext &ctx) {
			const auto reloadOnActivation = [=](Qt::ApplicationState state) {
				if (state == Qt::ApplicationActive) {
					session->api().cloudPassword().reload();
				}
			};
			QObject::connect(
				static_cast<QGuiApplication*>(QCoreApplication::instance()),
				&QGuiApplication::applicationStateChanged,
				ctx.container,
				reloadOnActivation);
			session->api().cloudPassword().reload();
			return SectionBuilder::WidgetToAdd{};
		});
	}

	if (Delta::UsesTelegramBackend(session)) {
		auto ttlLabel = rpl::combine(
			session->api().selfDestruct().periodDefaultHistoryTTL(),
			tr::lng_settings_ttl_after_off()
		) | rpl::map([](int ttl, const QString &none) {
			return ttl ? Ui::FormatTTL(ttl) : none;
		});

		builder.addButton({
			.id = u"security/ttl"_q,
			.title = tr::lng_settings_ttl_title(),
			.icon = { &st::menuIconTTL },
			.label = std::move(ttlLabel),
			.onClick = [showOther] {
				showOther(GlobalTTLId());
			},
			.keywords = { u"ttl"_q, u"auto-delete"_q, u"timer"_q },
		});
	}

	if (Delta::UsesTelegramBackend(session)) {
		builder.add([session, updateTrigger = rpl::duplicate(updateTrigger)](const WidgetContext &ctx) mutable {
			std::move(updateTrigger) | rpl::on_next([=] {
				session->api().selfDestruct().reload();
			}, ctx.container->lifetime());
			return SectionBuilder::WidgetToAdd{};
		});
	}

	auto passcodeHas = rpl::single(rpl::empty) | rpl::then(
		session->domain().local().localPasscodeChanged()
	) | rpl::map([=] {
		return session->domain().local().hasLocalPasscode();
	});
	auto passcodeLabel = rpl::combine(
		tr::lng_settings_cloud_password_on(),
		tr::lng_settings_cloud_password_off(),
		rpl::duplicate(passcodeHas)
	) | rpl::map([](const QString &on, const QString &off, bool has) {
		return has ? on : off;
	});

	builder.addButton({
		.id = u"security/passcode"_q,
		.title = tr::lng_settings_passcode_title(),
		.icon = { &st::menuIconLock },
		.label = std::move(passcodeLabel),
		.onClick = [=, passcodeHas = std::move(passcodeHas)]() mutable {
			if (rpl::variable<bool>(std::move(passcodeHas)).current()) {
				showOther(LocalPasscodeCheckId());
			} else {
				showOther(LocalPasscodeCreateId());
			}
		},
		.keywords = { u"passcode"_q, u"lock"_q, u"pin"_q },
	});

	if (Delta::UsesTelegramBackend(session) && session->passkeys().possible()) {
		auto passkeysLabel = rpl::combine(
			tr::lng_profile_loading(),
			(rpl::single(rpl::empty_value())
				| rpl::then(session->passkeys().requestList())) | rpl::map([=] {
				return session->passkeys().list().size();
			})
		) | rpl::map([=](const QString &loading, int count) {
			return !session->passkeys().listKnown()
				? loading
				: count == 1
				? session->passkeys().list().front().name
				: count
				? QString::number(count)
				: tr::lng_settings_cloud_password_off(tr::now);
		});

		auto passkeysShown = (rpl::single(rpl::empty_value())
			| rpl::then(session->passkeys().requestList())) | rpl::map([=] {
			return Platform::WebAuthn::IsSupported()
				|| !session->passkeys().list().empty();
		});

		builder.addButton({
			.id = u"security/passkeys"_q,
			.title = tr::lng_settings_passkeys_title(),
			.icon = { &st::menuIconPermissions },
			.label = std::move(passkeysLabel),
			.onClick = [=] {
				if (!session->passkeys().listKnown()) {
					return;
				}
				const auto count = session->passkeys().list().size();
				if (count == 0) {
					controller->show(Box([=](not_null<Ui::GenericBox*> box) {
						PasskeysNoneBox(box, session);
						box->boxClosing() | rpl::on_next([=] {
							if (session->passkeys().list().size()) {
								controller->showSettings(PasskeysId());
							}
						}, box->lifetime());
					}));
				} else {
					controller->showSettings(PasskeysId());
				}
			},
			.keywords = { u"passkeys"_q, u"biometric"_q },
			.shown = std::move(passkeysShown),
		});
	}

	if (Delta::UsesCoreBackend(session)) {
		builder.addButton({
			.id = u"security/blocked"_q,
			.title = tr::lng_settings_blocked_users(),
			.icon = { &st::menuIconBlock },
			.onClick = [=] { showOther(BlockedPeersId()); },
			.keywords = { u"blocked"_q, u"ban"_q },
		});
		return;
	}
	if (!Delta::UsesTelegramBackend(session)) {
		return;
	}

	auto blockedCount = rpl::combine(
		session->api().blockedPeers().slice(
		) | rpl::map([](const Api::BlockedPeers::Slice &data) {
			return data.total;
		}),
		tr::lng_settings_no_blocked_users()
	) | rpl::map([](int count, const QString &none) {
		return count ? QString::number(count) : none;
	});

	builder.addButton({
		.id = u"security/blocked"_q,
		.title = tr::lng_settings_blocked_users(),
		.icon = { &st::menuIconBlock },
		.label = std::move(blockedCount),
		.onClick = [=] {
			showOther(BlockedPeersId());
		},
		.keywords = { u"blocked"_q, u"ban"_q },
	});

	builder.add([session, updateTrigger = rpl::duplicate(updateTrigger)](const WidgetContext &ctx) mutable {
		std::move(updateTrigger) | rpl::on_next([=] {
			session->api().blockedPeers().reload();
		}, ctx.container->lifetime());
		return SectionBuilder::WidgetToAdd{};
	});

	using namespace rpl::mappers;
	builder.add([session, updateTrigger = rpl::duplicate(updateTrigger)](const WidgetContext &ctx) mutable {
		std::move(updateTrigger) | rpl::on_next([=] {
			session->api().websites().reload();
		}, ctx.container->lifetime());
		return SectionBuilder::WidgetToAdd{};
	});
	auto websiteCount = session->api().websites().totalValue();
	auto websiteCountText = rpl::duplicate(
		websiteCount
	) | rpl::filter(_1 > 0) | rpl::map([](int count) {
		return QString::number(count);
	});
	builder.addButton({
		.id = u"security/websites"_q,
		.title = tr::lng_settings_logged_in(),
		.icon = { &st::menuIconIpAddress },
		.label = std::move(websiteCountText),
		.onClick = [=] {
			showOther(WebsitesId());
		},
		.keywords = { u"websites"_q, u"login"_q, u"sessions"_q },
		.shown = rpl::duplicate(websiteCount) | rpl::map(_1 > 0),
	});

	builder.add([session, updateTrigger = rpl::duplicate(updateTrigger)](const WidgetContext &ctx) mutable {
		std::move(updateTrigger) | rpl::on_next([=] {
			session->api().authorizations().reload();
		}, ctx.container->lifetime());
		return SectionBuilder::WidgetToAdd{};
	});
	auto sessionCount = session->api().authorizations().totalValue(
	) | rpl::map([](int count) {
		return count ? QString::number(count) : QString();
	});
	builder.addButton({
		.id = u"security/sessions"_q,
		.title = tr::lng_settings_show_sessions(),
		.icon = { &st::menuIconDevices },
		.label = std::move(sessionCount),
		.onClick = [=] {
			showOther(SessionsId());
		},
		.keywords = { u"sessions"_q, u"devices"_q, u"active"_q },
	});


}

void OpenCoreCallExceptionsBox(
		not_null<Ui::GenericBox*> box,
		const QString &title,
		QStringList currentAddresses,
		Fn<void(QStringList)> onSave) {
	auto boxStyle = box->lifetime().make_state<style::Box>(st::defaultBox);
	boxStyle->shadowIgnoreTopSkip = true;
	box->setStyle(*boxStyle);
	box->setTitle(rpl::single(title));
	box->setWidth(st::boxWidth);
	box->setMaxHeight(style::ConvertScale(460));

	struct ContactEntry {
		QString address;
		QString name;
		QString subtitle;
		QString initial;
		QColor color;
		QImage avatar;
	};

	const auto loadAvatar = [](const QString &path, int size) {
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

	class CallExceptionRow final : public Ui::AbstractButton {
	public:
		CallExceptionRow(
			QWidget *parent,
			const ContactEntry &entry,
			bool checked)
		: AbstractButton(parent)
		, _entry(entry)
		, _checked(checked) {
			resize(st::boxWidth, st::defaultPeerListItem.height);
			setPointerCursor(true);
		}

		void setChecked(bool checked) {
			if (_checked != checked) {
				_checked = checked;
				update();
			}
		}

		[[nodiscard]] bool checked() const {
			return _checked;
		}

	protected:
		void paintEvent(QPaintEvent *) override {
			auto p = QPainter(this);
			auto hq = PainterHighQualityEnabler(p);

			if (isOver()) {
				p.fillRect(rect(), st::windowBgOver);
			}

			const auto padX = st::boxRowPadding.left();
			const auto avatarSize = st::defaultPeerListItem.photoSize;
			const auto avatarTop = (height() - avatarSize) / 2;
			const auto avatarRect = QRect(padX, avatarTop, avatarSize, avatarSize);

			QPainterPath clip;
			clip.addEllipse(QRectF(avatarRect));
			p.save();
			p.setClipPath(clip);
			if (!_entry.avatar.isNull()) {
				p.drawImage(avatarRect, _entry.avatar);
			} else {
				p.fillRect(avatarRect, _entry.color);
				p.setPen(Qt::white);
				p.setFont(st::semiboldFont);
				p.drawText(avatarRect, Qt::AlignCenter, _entry.initial);
			}
			p.restore();

			if (_checked) {
				p.setPen(QPen(st::windowActiveTextFg->c, 2.0));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(QRectF(avatarRect).adjusted(1, 1, -1, -1));

				const auto badgeD = 18;
				const auto badgeRect = QRectF(
					avatarRect.right() - badgeD + 3,
					avatarRect.bottom() - badgeD + 3,
					badgeD,
					badgeD);
				p.setPen(QPen(isOver() ? st::windowBgOver->c : st::windowBg->c, 2.0));
				p.setBrush(st::windowActiveTextFg->c);
				p.drawEllipse(badgeRect);

				QPainterPath check;
				const auto cx = badgeRect.center().x();
				const auto cy = badgeRect.center().y();
				check.moveTo(cx - 3.6, cy + 0.1);
				check.lineTo(cx - 1.1, cy + 2.7);
				check.lineTo(cx + 3.8, cy - 2.6);
				p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(check);
			}

			const auto textLeft = padX + avatarSize + 12;
			const auto availW = std::max(0, width() - padX - textLeft);

			p.setPen(st::windowFg);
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
		}

	private:
		ContactEntry _entry;
		bool _checked = false;
	};

	struct State {
		QSet<QString> selected;
		std::vector<ContactEntry> contacts;
		Ui::VerticalLayout *listHost = nullptr;
	};
	const auto state = box->lifetime().make_state<State>();
	for (const auto &a : currentAddresses) {
		state->selected.insert(a.trimmed().toLower());
	}

	const auto filterWrap = box->setPinnedToTopContent(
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
	const auto filter = filterWrap->entity();

	const auto container = box->verticalLayout();
	state->listHost = container->add(
		object_ptr<Ui::VerticalLayout>(container));

	const auto rebuild = [=] {
		if (!state->listHost) {
			return;
		}
		while (state->listHost->count() > 0) {
			delete state->listHost->widgetAt(0);
		}
		const auto q = filter->getLastText().trimmed().toLower();
		int shown = 0;
		for (const auto &entry : state->contacts) {
			if (!q.isEmpty()
				&& !entry.name.toLower().contains(q)
				&& !entry.address.contains(q)) {
				continue;
			}
			const auto row = state->listHost->add(
				object_ptr<CallExceptionRow>(
					state->listHost,
					entry,
					state->selected.contains(entry.address)));
			const auto addr = entry.address;
			row->setClickedCallback([=] {
				const auto next = !row->checked();
				row->setChecked(next);
				if (next) {
					state->selected.insert(addr);
				} else {
					state->selected.remove(addr);
				}
			});
			++shown;
		}
		if (shown == 0) {
			state->listHost->add(
				object_ptr<Ui::FlatLabel>(
					state->listHost,
					u"No matching contacts."_q,
					st::boxDividerLabel),
				st::boxRowPadding);
		}
		state->listHost->resizeToWidth(box->width());
	};

	filter->changes() | rpl::on_next(rebuild, filter->lifetime());

	state->listHost->add(
		object_ptr<Ui::FlatLabel>(
			state->listHost,
			u"Loading contacts…"_q,
			st::boxDividerLabel),
		st::boxRowPadding);

	const auto weak = base::make_weak(box);
	Delta::ListContacts([=](std::vector<Delta::ContactRow> contacts, QString) {
		if (!weak) {
			return;
		}
		state->contacts.clear();
		state->contacts.reserve(contacts.size());
		const auto avatarSize = st::defaultPeerListItem.photoSize;
		for (const auto &c : contacts) {
			const auto addr = c.address.trimmed().toLower();
			if (addr.isEmpty()) {
				continue;
			}
			ContactEntry e;
			e.address = addr;
			e.name = c.name.trimmed().isEmpty() ? c.address.trimmed() : c.name.trimmed();
			e.subtitle = (e.name.compare(c.address.trimmed(), Qt::CaseInsensitive) == 0)
				? QString()
				: c.address.trimmed();
			e.initial = e.name.left(1).toUpper();
			e.color = QColor(0x40, 0xa7, 0xe3);
			e.avatar = loadAvatar(c.avatar, avatarSize);
			state->contacts.push_back(std::move(e));
		}
		rebuild();
	});

	box->addButton(tr::lng_settings_save(), [=] {
		QStringList result;
		for (const auto &a : state->selected) {
			result.push_back(a);
		}
		result.sort();
		if (onSave) {
			onSave(std::move(result));
		}
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

void OpenCoreCallPrivacyBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		int accountId) {
	box->setTitle(tr::lng_edit_privacy_calls_title());
	box->setWidth(st::boxWidth);

	struct State {
		Delta::CoreCallPrivacy privacy;
		rpl::variable<QString> whoAlwaysLabel;
		rpl::variable<QString> whoNeverLabel;
		rpl::variable<QString> p2pAlwaysLabel;
		rpl::variable<QString> p2pNeverLabel;
		rpl::variable<bool> whoShowAlways = false;
		rpl::variable<bool> whoShowNever = false;
		rpl::variable<bool> p2pShowAlways = false;
		rpl::variable<bool> p2pShowNever = false;
	};
	const auto state = box->lifetime().make_state<State>();
	state->privacy = Delta::GetCoreCallPrivacy(accountId);

	const auto countLabel = [](const QStringList &list) {
		if (list.isEmpty()) {
			return u"Add"_q;
		}
		return (list.size() == 1)
			? u"1 contact"_q
			: u"%1 contacts"_q.arg(list.size());
	};

	const auto refreshLabels = [=] {
		const auto &p = state->privacy;
		state->whoAlwaysLabel = countLabel(p.whoAlwaysAllow);
		state->whoNeverLabel = countLabel(p.whoNeverAllow);
		state->p2pAlwaysLabel = countLabel(p.p2pAlwaysAllow);
		state->p2pNeverLabel = countLabel(p.p2pNeverAllow);
		state->whoShowAlways = (p.whoCanCall != Delta::CallPrivacyOption::Everybody);
		state->whoShowNever = (p.whoCanCall != Delta::CallPrivacyOption::Nobody);
		state->p2pShowAlways = (p.p2p != Delta::CallPrivacyOption::Everybody);
		state->p2pShowNever = (p.p2p != Delta::CallPrivacyOption::Nobody);
	};
	refreshLabels();

	const auto container = box->verticalLayout();

	const auto addOptionGroup = [&](
			const QString &heading,
			Delta::CallPrivacyOption initial,
			Fn<void(Delta::CallPrivacyOption)> onChanged,
			rpl::variable<bool> &showAlways,
			rpl::variable<QString> &alwaysLabel,
			Fn<void()> onAlwaysClick,
			rpl::variable<bool> &showNever,
			rpl::variable<QString> &neverLabel,
			Fn<void()> onNeverClick) {
		Ui::AddSubsectionTitle(container, rpl::single(heading));
		const auto group = std::make_shared<Ui::RadiobuttonGroup>(int(initial));
		const auto addRadio = [&](Delta::CallPrivacyOption opt, const QString &text) {
			container->add(
				object_ptr<Ui::Radiobutton>(
					container,
					group,
					int(opt),
					text,
					st::defaultBoxCheckbox),
				QMargins(
					st::boxRowPadding.left(),
					st::defaultVerticalListSkip,
					st::boxRowPadding.right(),
					0));
		};
		addRadio(Delta::CallPrivacyOption::Everybody, u"Everybody"_q);
		addRadio(Delta::CallPrivacyOption::MyContacts, u"My Contacts"_q);
		addRadio(Delta::CallPrivacyOption::Nobody, u"Nobody"_q);
		group->setChangedCallback([=](int value) {
			onChanged(static_cast<Delta::CallPrivacyOption>(value));
			refreshLabels();
		});

		Ui::AddSkip(container);
		const auto alwaysWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		AddButtonWithLabel(
			alwaysWrap->entity(),
			rpl::single(u"Always Allow"_q),
			alwaysLabel.value(),
			st::settingsButtonNoIcon
		)->setClickedCallback(std::move(onAlwaysClick));
		alwaysWrap->toggleOn(showAlways.value(), anim::type::instant);

		const auto neverWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		AddButtonWithLabel(
			neverWrap->entity(),
			rpl::single(u"Never Allow"_q),
			neverLabel.value(),
			st::settingsButtonNoIcon
		)->setClickedCallback(std::move(onNeverClick));
		neverWrap->toggleOn(showNever.value(), anim::type::instant);
	};

	const auto removeConflicts = [](QStringList &opposite, const QStringList &chosen) {
		for (const auto &a : chosen) {
			opposite.removeAll(a);
		}
	};

	addOptionGroup(
		u"Who can call me"_q,
		state->privacy.whoCanCall,
		[=](Delta::CallPrivacyOption opt) { state->privacy.whoCanCall = opt; },
		state->whoShowAlways,
		state->whoAlwaysLabel,
		[=] {
			controller->show(Box(
				OpenCoreCallExceptionsBox,
				u"Always Allow Calls"_q,
				state->privacy.whoAlwaysAllow,
				[=](QStringList chosen) {
					state->privacy.whoAlwaysAllow = chosen;
					removeConflicts(state->privacy.whoNeverAllow, chosen);
					refreshLabels();
				}));
		},
		state->whoShowNever,
		state->whoNeverLabel,
		[=] {
			controller->show(Box(
				OpenCoreCallExceptionsBox,
				u"Never Allow Calls"_q,
				state->privacy.whoNeverAllow,
				[=](QStringList chosen) {
					state->privacy.whoNeverAllow = chosen;
					removeConflicts(state->privacy.whoAlwaysAllow, chosen);
					refreshLabels();
				}));
		});

	Ui::AddSkip(container);
	Ui::AddDivider(container);
	Ui::AddSkip(container);

	addOptionGroup(
		u"Peer-to-Peer"_q,
		state->privacy.p2p,
		[=](Delta::CallPrivacyOption opt) { state->privacy.p2p = opt; },
		state->p2pShowAlways,
		state->p2pAlwaysLabel,
		[=] {
			controller->show(Box(
				OpenCoreCallExceptionsBox,
				u"Always Allow Peer-to-Peer"_q,
				state->privacy.p2pAlwaysAllow,
				[=](QStringList chosen) {
					state->privacy.p2pAlwaysAllow = chosen;
					removeConflicts(state->privacy.p2pNeverAllow, chosen);
					refreshLabels();
				}));
		},
		state->p2pShowNever,
		state->p2pNeverLabel,
		[=] {
			controller->show(Box(
				OpenCoreCallExceptionsBox,
				u"Never Allow Peer-to-Peer"_q,
				state->privacy.p2pNeverAllow,
				[=](QStringList chosen) {
					state->privacy.p2pNeverAllow = chosen;
					removeConflicts(state->privacy.p2pAlwaysAllow, chosen);
					refreshLabels();
				}));
		});

	Ui::AddSkip(container);
	Ui::AddDividerText(
		container,
		rpl::single(u"Peer-to-peer calls reveal your IP address to the other participant. Choosing Nobody forces calls through the relay server (non-P2P) to keep your IP private."_q));

	box->addButton(tr::lng_settings_save(), [=] {
		Delta::SetCoreCallPrivacy(accountId, state->privacy);
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

void BuildCoreCallPrivacySection(SectionBuilder &builder) {
	const auto session = builder.session();
	const auto controller = builder.controller();
	if (!controller || !Delta::UsesCoreBackend(session)) {
		return;
	}
	const auto accountId = Delta::ActiveAccountId();
	if (accountId <= 0) {
		return;
	}

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"privacy/core_calls_section"_q,
		.title = tr::lng_settings_section_privacy(),
		.keywords = { u"privacy"_q, u"calls"_q, u"p2p"_q },
	});

	auto label = rpl::single(rpl::empty)
		| rpl::then(Delta::CoreCallPrivacyChanges())
		| rpl::map([accountId] {
			return Delta::CoreCallPrivacySummary(accountId);
		});

	builder.addButton({
		.id = u"privacy/core_calls"_q,
		.title = tr::lng_settings_calls(),
		.icon = { &st::menuIconPhone },
		.label = std::move(label),
		.onClick = [controller, accountId] {
			controller->show(Box(OpenCoreCallPrivacyBox, controller, accountId));
		},
		.keywords = { u"calls"_q, u"p2p"_q, u"peer"_q, u"relay"_q },
	});
}

void BuildConfirmationExtensions(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto hasExtensions = !Core::App().settings().noWarningExtensions().empty()
		|| !Core::App().settings().ipRevealWarning();

	if (!hasExtensions) {
		return;
	}

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"privacy/file_confirmations"_q,
		.title = tr::lng_settings_file_confirmations(),
		.keywords = { u"extensions"_q, u"files"_q, u"confirmations"_q },
	});

	builder.addButton({
		.id = u"privacy/file_confirmations_button"_q,
		.title = tr::lng_settings_edit_extensions(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box(OpenFileConfirmationsBox));
		},
		.keywords = { u"extensions"_q, u"files"_q, u"confirmations"_q },
	});

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_edit_extensions_about());
}

void BuildPrivacySecuritySectionContent(SectionBuilder &builder) {
	auto updateOnTick = rpl::single(
	) | rpl::then(base::timer_each(kUpdateTimeout));
	const auto trigger = [&] {
		return rpl::duplicate(updateOnTick);
	};

	BuildSecuritySection(builder, trigger());
	BuildCoreCallPrivacySection(builder);
	BuildConfirmationExtensions(builder);
}

class PrivacySecurity : public Section<PrivacySecurity> {
public:
	PrivacySecurity(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = PrivacySecurity::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_section_privacy,
	.icon = &st::menuIconLock,
}, [](SectionBuilder &builder) {
	BuildPrivacySecuritySectionContent(builder);
});

const SectionBuildMethod kPrivacySecuritySection = kMeta.build;

PrivacySecurity::PrivacySecurity(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
	[[maybe_unused]] auto preload = base::SystemUnlockStatus();
}

rpl::producer<QString> PrivacySecurity::title() {
	return tr::lng_settings_section_privacy();
}

void PrivacySecurity::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kPrivacySecuritySection);
	Ui::ResizeFitChild(this, content);
}

} // namespace

Type PrivacySecurityId() {
	return PrivacySecurity::Id();
}

} // namespace Settings
