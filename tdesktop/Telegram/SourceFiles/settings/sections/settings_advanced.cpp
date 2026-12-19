/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_advanced.h"

#include "delta/account_backend.h"
#include "delta/delta_gif.h"
#include "delta/delta_boxes.h"
#include "delta/delta_bridge.h"
#include "delta/delta_core_manager.h"
#include "delta/delta_updater.h"
#include "ui/abstract_button.h"
#include "ui/painter.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/scroll_area.h"

#include "rpl/event_stream.h"

#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <memory>

extern bool DeltaTelGlProbeAllowsEnable();
#include "api/api_global_privacy.h"
#include "apiwrap.h"
#include "base/platform/base_platform_custom_app_icon.h"
#include "base/platform/base_platform_info.h"
#include "base/call_delayed.h"
#include "base/screen_reader_state.h"
#include "boxes/about_box.h"
#include "boxes/auto_download_box.h"
#include "boxes/connection_box.h"
#include "boxes/download_path_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "core/launcher.h"
#include "core/update_channel.h"
#include "core/update_checker.h"
#include "data/data_auto_download.h"
#include "data/data_session.h"
#include "export/export_manager.h"
#include "info/downloads/info_downloads_widget.h"
#include "info/info_memento.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "mtproto/facade.h"
#include "mtproto/mtp_instance.h"
#include "platform/platform_specific.h"
#include "settings/sections/settings_chat.h"
#include "settings/sections/settings_local_storage.h"
#include "settings/sections/settings_main.h"
#include "settings/sections/settings_privacy_security.h"
#include "settings/sections/settings_relays.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "settings/settings_experimental.h"
#include "settings/settings_power_saving.h"
#include "storage/localstorage.h"
#include "storage/storage_domain.h"
#include "tray.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/gl/gl_detection.h"
#include "ui/layers/generic_box.h"
#include "ui/platform/ui_platform_window.h"
#include "ui/text/format_values.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/painter.h"
#include "ui/power_saving.h"
#include "ui/rp_widget.h"
#include "ui/screen_reader_mode.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "window/window_controller.h"
#include "window/window_saved_windows.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#ifdef Q_OS_MACOS
#include "base/platform/mac/base_confirm_quit.h"
#include "platform/mac/window_title_settings_mac.h"
#endif // Q_OS_MACOS

#include "boxes/dictionaries_manager.h"
#include "chat_helpers/spellchecker_common.h"
#include "spellcheck/platform/platform_spellcheck.h"

#include <ksandbox.h>

namespace Settings {
namespace {

using namespace Builder;

#if defined Q_OS_MACOS && !defined OS_MAC_STORE
[[nodiscard]] const QImage &IconMacRound() {
	static const auto result = QImage(u":/gui/art/icon_round512@2x.png"_q);
	return result;
}
#endif // Q_OS_MACOS && !OS_MAC_STORE

void BuildDataStorageSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto container = builder.container();
	const auto session = builder.session();
	const auto account = &session->account();

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/data_storage"_q,
		.title = tr::lng_settings_data_storage(),
		.keywords = { u"storage"_q, u"data"_q, u"download"_q, u"connection"_q },
	});

	if (Delta::UsesCoreBackend(session) && Delta::OwnsSession(session)) {
		builder.addButton({
			.id = u"advanced/app-picker-url"_q,
			.title = rpl::single(u"App picker URL"_q),
			.icon = { &st::menuIconBot },
			.onClick = [=] { Delta::ShowAppPickerUrl(controller); },
			.keywords = { u"apps"_q, u"webxdc"_q, u"store"_q },
		});

		builder.addButton({
			.id = u"advanced/relays"_q,
			.title = rpl::single(u"Relays"_q),
			.icon = { &st::menuIconNetwork },
			.onClick = [showOther = builder.showOther()] { showOther(Settings::RelaysId()); },
			.keywords = { u"relays"_q, u"transports"_q, u"server"_q, u"chatmail"_q },
		});
	}

	if (Delta::UsesTelegramBackend(session)) {
		const auto connectionType = [=] {
			const auto transport = account->mtp().dctransport();
			if (!Core::App().settings().proxy().isEnabled()) {
				return transport.isEmpty()
					? tr::lng_connection_auto_connecting(tr::now)
					: tr::lng_connection_auto(tr::now, lt_transport, transport);
			} else {
				return transport.isEmpty()
					? tr::lng_connection_proxy_connecting(tr::now)
					: tr::lng_connection_proxy(tr::now, lt_transport, transport);
			}
		};
		builder.addButton({
			.id = u"advanced/connection_type"_q,
			.title = tr::lng_settings_connection_type(),
			.icon = { &st::menuIconNetwork },
			.label = rpl::merge(
				Core::App().settings().proxy().connectionTypeChanges(),
				tr::lng_connection_auto_connecting() | rpl::to_empty
			) | rpl::map(connectionType),
			.onClick = [=] {
				controller->window().show(
					ProxiesBoxController::CreateOwningBox(account));
			},
			.keywords = { u"connection"_q, u"proxy"_q, u"network"_q, u"vpn"_q },
		});
	}

	const auto showDownloadPath = container
		? container->lifetime().make_state<rpl::variable<bool>>(
			!Core::App().settings().askDownloadPath())
		: nullptr;

	auto downloadLabel = Core::App().settings().downloadPathValue(
	) | rpl::map([](const QString &text) {
		if (text.isEmpty()) {
			return Core::App().canReadDefaultDownloadPath()
				? tr::lng_download_path_default(tr::now)
				: tr::lng_download_path_temp(tr::now);
		} else if (text == FileDialog::Tmp()) {
			return tr::lng_download_path_temp(tr::now);
		}
		return QDir::toNativeSeparators(text);
	});

	builder.addButton({
		.id = u"advanced/download_path"_q,
		.title = tr::lng_download_path(),
		.icon = { &st::menuIconShowInFolder },
		.label = std::move(downloadLabel),
		.onClick = [=] {
			controller->show(Box<DownloadPathBox>(controller));
		},
		.keywords = { u"download"_q, u"path"_q, u"folder"_q },
		.shown = showDownloadPath
			? showDownloadPath->value()
			: rpl::single(true) | rpl::type_erased,
	});

	builder.addButton({
		.id = u"advanced/storage"_q,
		.title = tr::lng_settings_manage_local_storage(),
		.icon = { &st::menuIconStorage },
		.onClick = [=] {
			controller->showSettings(LocalStorageId());
		},
		.keywords = { u"storage"_q, u"cache"_q, u"local"_q },
	});

	builder.addButton({
		.id = u"advanced/downloads"_q,
		.title = tr::lng_downloads_section(),
		.icon = { &st::menuIconDownload },
		.onClick = [=] {
			if (controller) {
				controller->showSection(
					Info::Downloads::Make(controller->session().user()));
			}
		},
		.keywords = { u"downloads"_q, u"files"_q },
	});

	const auto askDownloadPath = builder.addButton({
		.id = u"advanced/ask_download"_q,
		.title = tr::lng_download_path_ask(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(Core::App().settings().askDownloadPath()),
		.keywords = { u"download"_q, u"path"_q, u"ask"_q },
	});

	if (askDownloadPath) {
		askDownloadPath->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != Core::App().settings().askDownloadPath());
		}) | rpl::on_next([=](bool checked) {
			Core::App().settings().setAskDownloadPath(checked);
			Core::App().saveSettingsDelayed();
			if (showDownloadPath) {
				*showDownloadPath = !checked;
			}
		}, askDownloadPath->lifetime());
	}

	builder.addSkip(st::settingsCheckboxesSkip);
}

void BuildAutoDownloadSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto container = builder.container();
	const auto session = builder.session();
	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/auto_download"_q,
		.title = tr::lng_media_auto_settings(),
		.keywords = { u"auto"_q, u"download"_q, u"media"_q },
	});

	using Source = Data::AutoDownload::Source;

	struct State {
		rpl::event_stream<> changes;
	};
	const auto state = container
		? container->lifetime().make_state<State>()
		: nullptr;
	const auto shouldBeChecked = [=](Source source) {
		return HasEnabledTypes(session->settings().autoDownload(), source);
	};
	const auto add = [&](
			QString id,
			rpl::producer<QString> title,
			const style::icon *icon,
			Source source,
			QStringList keywords) {
		const auto row = builder.addButton({
			.id = std::move(id),
			.title = std::move(title),
			.icon = { icon },
			.onClick = [=] {
				auto box = Box<AutoDownloadBox>(session, source);
				box->boxClosing() | rpl::on_next(crl::guard(container, [=] {
					state->changes.fire({});
				}), box->lifetime());
				controller->show(std::move(box));
			},
			.keywords = std::move(keywords),
		});
		if (!row) {
			return;
		}
		const auto [toggle, checkView] = AddSeparatedToggle(
			row,
			st::settingsButton,
			shouldBeChecked(source));
		state->changes.events() | rpl::on_next([=] {
			checkView->setChecked(shouldBeChecked(source), anim::type::normal);
		}, row->lifetime());
		toggle->clicks() | rpl::on_next([=] {
			auto &data = session->settings().autoDownload();
			const auto enable = !checkView->checked();
			if (enable) {
				SetDefaultsForSource(data, source);
				session->data().photoLoadSettingsChanged();
				session->data().documentLoadSettingsChanged();
			} else {
				SetDisabledForSource(data, source);
				session->data().checkPlayingAnimations();
			}
			session->saveSettingsDelayed();
			state->changes.fire({});
		}, toggle->lifetime());
	};

	add(
		u"advanced/auto_download_private"_q,
		tr::lng_media_auto_in_private(),
		&st::menuIconProfile,
		Source::User,
		{ u"auto"_q, u"download"_q, u"private"_q, u"media"_q });
	add(
		u"advanced/auto_download_groups"_q,
		tr::lng_media_auto_in_groups(),
		&st::menuIconGroups,
		Source::Group,
		{ u"auto"_q, u"download"_q, u"groups"_q, u"media"_q });
	add(
		u"advanced/auto_download_channels"_q,
		tr::lng_media_auto_in_channels(),
		&st::menuIconChannel,
		Source::Channel,
		{ u"auto"_q, u"download"_q, u"channels"_q, u"media"_q });

	builder.addSkip(st::settingsCheckboxesSkip);
}

void BindTitleChatNameCheckbox(not_null<Ui::Checkbox*> checkbox) {
	const auto settings = &Core::App().settings();
	settings->windowTitleContentChanges(
	) | rpl::on_next([=](Core::WindowTitleContent content) {
		checkbox->setChecked(
			!content.hideChatName,
			Ui::Checkbox::NotifyAboutChange::DontNotify);
	}, checkbox->lifetime());
	checkbox->checkedChanges() | rpl::on_next([=](bool checked) {
		auto updated = settings->windowTitleContent();
		if (checked == updated.hideChatName) {
			updated.hideChatName = !checked;
			settings->setWindowTitleContent(updated);
			Core::App().saveSettingsDelayed();
		}
	}, checkbox->lifetime());
}

#ifdef Q_OS_MACOS
void BindTitleChatIconCheckbox(not_null<Ui::Checkbox*> checkbox) {
	Platform::WindowTitleCustomizationChanges() | rpl::on_next([=] {
		checkbox->setChecked(
			Platform::WindowTitleChatIconShown(),
			Ui::Checkbox::NotifyAboutChange::DontNotify);
	}, checkbox->lifetime());
	checkbox->checkedChanges() | rpl::on_next([](bool checked) {
		Platform::SetWindowTitleChatIconShown(checked);
	}, checkbox->lifetime());
}
#endif // Q_OS_MACOS

void BuildWindowTitleSection(SectionBuilder &builder) {
	const auto settings = &Core::App().settings();

	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/window_title"_q,
		.title = tr::lng_settings_window_system(),
		.keywords = { u"window"_q, u"title"_q, u"frame"_q },
	});

	const auto content = [=] {
		return settings->windowTitleContent();
	};

	const auto showChatName = builder.addCheckbox({
		.id = u"advanced/title_chat_name"_q,
		.title = tr::lng_settings_title_chat_name(),
		.checked = !content().hideChatName,
		.keywords = { u"title"_q, u"chat"_q, u"name"_q },
	});
	if (showChatName) {
		BindTitleChatNameCheckbox(showChatName);
	}

#ifdef Q_OS_MACOS
	if (const auto icon = builder.addCheckbox({
		.id = u"advanced/title_chat_icon"_q,
		.title = tr::lng_settings_title_chat_icon(),
		.checked = Platform::WindowTitleChatIconShown(),
		.keywords = { u"title"_q, u"chat"_q, u"icon"_q, u"photo"_q },
	})) {
		BindTitleChatIconCheckbox(icon);
	}
#endif // Q_OS_MACOS

	const auto showAccountName = (Core::App().domain().accountsAuthedCount() > 1)
		? builder.addCheckbox({
			.id = u"advanced/title_account_name"_q,
			.title = tr::lng_settings_title_account_name(),
			.checked = !content().hideAccountName,
			.keywords = { u"title"_q, u"account"_q, u"name"_q },
		})
		: nullptr;
	if (showAccountName) {
		showAccountName->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked == content().hideAccountName);
		}) | rpl::on_next([=](bool checked) {
			auto updated = content();
			updated.hideAccountName = !checked;
			settings->setWindowTitleContent(updated);
			Core::App().saveSettingsDelayed();
		}, showAccountName->lifetime());
	}

	const auto showTotalUnread = builder.addCheckbox({
		.id = u"advanced/title_total_unread"_q,
		.title = tr::lng_settings_title_total_count(),
		.checked = !content().hideTotalUnread,
		.keywords = { u"title"_q, u"unread"_q, u"count"_q, u"badge"_q },
	});
	if (showTotalUnread) {
		showTotalUnread->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked == content().hideTotalUnread);
		}) | rpl::on_next([=](bool checked) {
			auto updated = content();
			updated.hideTotalUnread = !checked;
			settings->setWindowTitleContent(updated);
			Core::App().saveSettingsDelayed();
		}, showTotalUnread->lifetime());
	}

	if (Ui::Platform::NativeWindowFrameSupported()) {
		const auto nativeFrame = builder.addCheckbox({
			.id = u"advanced/native_frame"_q,
			.title = Platform::IsWayland()
				? tr::lng_settings_qt_frame()
				: tr::lng_settings_native_frame(),
			.checked = settings->nativeWindowFrame(),
			.keywords = { u"frame"_q, u"native"_q, u"window"_q, u"border"_q },
		});
		if (nativeFrame) {
			nativeFrame->checkedChanges(
			) | rpl::filter([](bool checked) {
				return (checked != Core::App().settings().nativeWindowFrame());
			}) | rpl::on_next([=](bool checked) {
				Core::App().settings().setNativeWindowFrame(checked);
				Core::App().saveSettingsDelayed();
			}, nativeFrame->lifetime());
		}
	}

	builder.addSkip();
}

#if !defined Q_OS_WIN && !defined Q_OS_MACOS
void BuildWindowCloseBehaviorSection(SectionBuilder &builder) {
	using Behavior = Core::Settings::CloseBehavior;

	const auto settings = &Core::App().settings();
	auto shown = Platform::TrayIconSupported()
		? (Core::App().settings().workModeValue(
			) | rpl::map([](Core::Settings::WorkMode mode) {
				return (mode == Core::Settings::WorkMode::WindowOnly);
			}) | rpl::distinct_until_changed() | rpl::type_erased)
		: rpl::producer<bool>(nullptr);

	builder.scope([&] {
		builder.addDivider();
		builder.addSkip();
		builder.addSubsectionTitle({
			.id = u"advanced/window_close"_q,
			.title = tr::lng_settings_window_close(),
			.keywords = { u"close"_q, u"window"_q, u"background"_q, u"quit"_q, u"taskbar"_q, u"minimize"_q },
		});

		builder.add([settings](const WidgetContext &ctx) {
			const auto container = ctx.container.get();
			auto wrap = object_ptr<Ui::VerticalLayout>(container);
			const auto inner = wrap.data();

			const auto group = std::make_shared<Ui::RadioenumGroup<Behavior>>(
				settings->closeBehavior());
			const auto addRadio = [&](Behavior value, const QString &label) {
				inner->add(
					object_ptr<Ui::Radioenum<Behavior>>(
						inner,
						group,
						value,
						label,
						st::settingsSendType),
					st::settingsSendTypePadding);
			};

			addRadio(
				Behavior::RunInBackground,
				tr::lng_settings_run_in_background(tr::now));
			addRadio(
				Behavior::CloseToTaskbar,
				tr::lng_settings_close_to_taskbar(tr::now));
			addRadio(
				Behavior::Quit,
				tr::lng_settings_quit_on_close(tr::now));

			group->value() | rpl::filter([=](Behavior value) {
				return (value != settings->closeBehavior());
			}) | rpl::on_next([=](Behavior value) {
				settings->setCloseBehavior(value);
				Local::writeSettings();
			}, inner->lifetime());

			return SectionBuilder::WidgetToAdd{ .widget = std::move(wrap) };
		});

		builder.addSkip();
	}, std::move(shown));
}
#endif // !Q_OS_WIN && !Q_OS_MACOS

void BuildSystemIntegrationSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto settings = &Core::App().settings();

	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/system_integration"_q,
		.title = tr::lng_settings_system_integration(),
		.keywords = { u"system"_q, u"tray"_q, u"startup"_q, u"autostart"_q },
	});

	using WorkMode = Core::Settings::WorkMode;

	if (Platform::TrayIconSupported()) {
		const auto trayEnabled = [=] {
			const auto workMode = settings->workMode();
			return (workMode == WorkMode::TrayOnly)
				|| (workMode == WorkMode::WindowAndTray);
		};
		const auto tray = builder.addCheckbox({
			.id = u"advanced/tray"_q,
			.title = tr::lng_settings_workmode_tray(),
			.checked = trayEnabled(),
			.keywords = { u"tray"_q, u"icon"_q, u"system"_q },
		});

		const auto taskbarEnabled = [=] {
			const auto workMode = settings->workMode();
			return (workMode == WorkMode::WindowOnly)
				|| (workMode == WorkMode::WindowAndTray);
		};
		const auto taskbar = Platform::SkipTaskbarSupported()
			? builder.addCheckbox({
				.id = u"advanced/taskbar"_q,
				.title = tr::lng_settings_workmode_window(),
				.checked = taskbarEnabled(),
				.keywords = { u"taskbar"_q, u"window"_q },
			})
			: nullptr;

		const auto monochrome = Platform::HasMonochromeSetting()
			? builder.addCheckbox({
				.id = u"advanced/monochrome_icon"_q,
				.title = tr::lng_settings_monochrome_icon(),
				.checked = settings->trayIconMonochrome(),
				.keywords = { u"monochrome"_q, u"icon"_q, u"tray"_q },
				.shown = tray
					? tray->checkedValue()
					: rpl::single(trayEnabled()),
			})
			: nullptr;

		if (monochrome) {
			monochrome->checkedChanges(
			) | rpl::filter([=](bool value) {
				return (value != settings->trayIconMonochrome());
			}) | rpl::on_next([=](bool value) {
				settings->setTrayIconMonochrome(value);
				Core::App().saveSettingsDelayed();
			}, monochrome->lifetime());
		}

		const auto updateWorkmode = [=] {
			const auto newMode = (tray && tray->checked())
				? ((!taskbar || taskbar->checked())
					? WorkMode::WindowAndTray
					: WorkMode::TrayOnly)
				: WorkMode::WindowOnly;
			if ((newMode == WorkMode::WindowAndTray
				|| newMode == WorkMode::TrayOnly)
				&& settings->workMode() != newMode) {
				cSetSeenTrayTooltip(false);
			}
			settings->setWorkMode(newMode);
			Core::App().saveSettingsDelayed();
		};

		if (tray) {
			tray->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return (checked != trayEnabled());
			}) | rpl::on_next([=](bool checked) {
				if (!checked && taskbar && !taskbar->checked()) {
					taskbar->setChecked(true);
				} else {
					updateWorkmode();
				}
			}, tray->lifetime());
		}

		if (taskbar) {
			taskbar->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return (checked != taskbarEnabled());
			}) | rpl::on_next([=](bool checked) {
				if (!checked && tray && !tray->checked()) {
					tray->setChecked(true);
				} else {
					updateWorkmode();
				}
			}, taskbar->lifetime());
		}
	}

#ifdef Q_OS_MACOS
	const auto warnBeforeQuit = builder.addCheckbox({
		.id = u"advanced/warn_before_quit"_q,
		.title = tr::lng_settings_mac_warn_before_quit(
			lt_text,
			rpl::single(Platform::ConfirmQuit::QuitKeysString())),
		.checked = settings->macWarnBeforeQuit(),
		.keywords = { u"quit"_q, u"warn"_q, u"close"_q },
	});
	if (warnBeforeQuit) {
		warnBeforeQuit->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != settings->macWarnBeforeQuit());
		}) | rpl::on_next([=](bool checked) {
			settings->setMacWarnBeforeQuit(checked);
			Core::App().saveSettingsDelayed();
		}, warnBeforeQuit->lifetime());
	}

	const auto systemReplace = builder.addCheckbox({
		.id = u"advanced/system_text_replace"_q,
		.title = tr::lng_settings_system_text_replace(),
		.checked = settings->systemTextReplace(),
		.keywords = { u"text"_q, u"replace"_q, u"system"_q },
	});
	if (systemReplace) {
		systemReplace->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != settings->systemTextReplace());
		}) | rpl::on_next([=](bool checked) {
			settings->setSystemTextReplace(checked);
			Core::App().saveSettingsDelayed();
		}, systemReplace->lifetime());
	}

#ifndef OS_MAC_STORE
	const auto roundIconEnabled = [=] {
		const auto digest = base::Platform::CurrentCustomAppIconDigest();
		return digest && (settings->macRoundIconDigest() == digest);
	};
	const auto roundIcon = builder.addCheckbox({
		.id = u"advanced/round_icon"_q,
		.title = tr::lng_settings_mac_round_icon(),
		.checked = roundIconEnabled(),
		.keywords = { u"icon"_q, u"round"_q, u"dock"_q },
	});
	if (roundIcon) {
		roundIcon->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != roundIconEnabled());
		}) | rpl::on_next([=](bool checked) {
			const auto digest = checked
				? base::Platform::SetCustomAppIcon(IconMacRound())
				: std::optional<uint64>();
			if (!checked) {
				base::Platform::ClearCustomAppIcon();
			}
			Window::OverrideApplicationIcon(checked ? IconMacRound() : QImage());
			Core::App().refreshApplicationIcon();
			settings->setMacRoundIconDigest(digest);
			Core::App().saveSettings();
		}, roundIcon->lifetime());
	}
#endif // OS_MAC_STORE
#elif defined Q_OS_WIN // Q_OS_MACOS
	using Behavior = Core::Settings::CloseBehavior;

	const auto container = builder.container();
	const auto closeToTaskbarShown = container
		? container->lifetime().make_state<rpl::variable<bool>>(
			!Core::App().tray().has())
		: nullptr;

	if (closeToTaskbarShown) {
		settings->workModeValue(
		) | rpl::on_next([=](WorkMode) {
			*closeToTaskbarShown = !Core::App().tray().has();
		}, container->lifetime());
	}

	const auto closeToTaskbar = builder.addCheckbox({
		.id = u"advanced/close_to_taskbar"_q,
		.title = tr::lng_settings_close_to_taskbar(),
		.checked = settings->closeBehavior() == Behavior::CloseToTaskbar,
		.keywords = { u"close"_q, u"taskbar"_q, u"minimize"_q },
		.shown = closeToTaskbarShown
			? closeToTaskbarShown->value()
			: rpl::single(false),
	});
	if (closeToTaskbar) {
		closeToTaskbar->checkedChanges(
		) | rpl::map([=](bool checked) {
			return checked ? Behavior::CloseToTaskbar : Behavior::Quit;
		}) | rpl::filter([=](Behavior value) {
			return (settings->closeBehavior() != value);
		}) | rpl::on_next([=](Behavior value) {
			settings->setCloseBehavior(value);
			Local::writeSettings();
		}, closeToTaskbar->lifetime());
	}
#endif // Q_OS_MACOS || Q_OS_WIN

	if (Platform::AutostartSupported()) {
		const auto minimizedToggled = [=] {
			// Starting hidden must not conceal a verified launch lock.
			return cStartMinimized()
				&& controller
				&& !controller->session().domain().local().hasLocalPasscode();
		};

		const auto autostart = builder.addCheckbox({
			.id = u"advanced/autostart"_q,
			.title = tr::lng_settings_auto_start(),
			.checked = cAutoStart(),
			.keywords = { u"autostart"_q, u"startup"_q, u"boot"_q },
		});

		const auto minimized = builder.addCheckbox({
			.id = u"advanced/start_minimized"_q,
			.title = tr::lng_settings_start_min(),
			.checked = minimizedToggled(),
			.keywords = { u"minimized"_q, u"startup"_q, u"hidden"_q },
			.shown = autostart
				? autostart->checkedValue()
				: rpl::single(cAutoStart()),
		});

		if (autostart) {
			autostart->checkedChanges(
			) | rpl::filter([](bool checked) {
				return (checked != cAutoStart());
			}) | rpl::on_next([=](bool checked) {
				const auto weak = base::make_weak(controller);
				cSetAutoStart(checked);
				Platform::AutostartToggle(checked, crl::guard(autostart, [=](
						bool enabled) {
					if (checked && !enabled && weak) {
						weak->window().showToast(
							Lang::Hard::AutostartEnableError());
					}
					Ui::PostponeCall(autostart, [=] {
						autostart->setChecked(enabled);
					});
					if (enabled || !minimized || !minimized->checked()) {
						Local::writeSettings();
					} else if (minimized) {
						minimized->setChecked(false);
					}
				}));
			}, autostart->lifetime());

			if (controller) {
				Platform::AutostartRequestStateFromSystem(crl::guard(
					controller,
					[=](bool enabled) { autostart->setChecked(enabled); }));
			}
		}

		if (minimized && controller) {
			minimized->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return (checked != minimizedToggled());
			}) | rpl::on_next([=](bool checked) {
				// Refuse a verified launch lock, as the checkbox does.
				if (controller->session().domain().local().hasLocalPasscode()) {
					minimized->setChecked(false);
					controller->show(Ui::MakeInformBox(
						tr::lng_error_start_minimized_passcoded()));
				} else {
					cSetStartMinimized(checked);
					Local::writeSettings();
				}
			}, minimized->lifetime());

			controller->session().domain().local().localPasscodeChanged(
			) | rpl::on_next([=] {
				minimized->setChecked(minimizedToggled());
			}, minimized->lifetime());
		}
	}

	const auto restoreWindows = builder.addCheckbox({
		.id = u"advanced/restore_windows"_q,
		.title = tr::lng_settings_restore_windows(),
		.checked = Core::App().savedWindows()->restoreOnLaunch(),
		.keywords = {
			u"restore"_q,
			u"windows"_q,
			u"launch"_q,
			u"startup"_q,
			u"reopen"_q,
			u"session"_q,
		},
	});
	if (restoreWindows) {
		restoreWindows->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != Core::App().savedWindows()->restoreOnLaunch());
		}) | rpl::on_next([=](bool checked) {
			Core::App().savedWindows()->setRestoreOnLaunch(checked);
		}, restoreWindows->lifetime());
	}

	if (Platform::IsWindows() && !Platform::IsWindowsStoreBuild()) {
		const auto sendto = builder.addCheckbox({
			.id = u"advanced/sendto"_q,
			.title = tr::lng_settings_add_sendto(),
			.checked = cSendToMenu(),
			.keywords = { u"sendto"_q, u"send"_q, u"menu"_q, u"context"_q },
		});
		if (sendto) {
			sendto->checkedChanges(
			) | rpl::filter([](bool checked) {
				return (checked != cSendToMenu());
			}) | rpl::on_next([](bool checked) {
				cSetSendToMenu(checked);
				psSendToMenu(checked);
				Local::writeSettings();
			}, sendto->lifetime());
		}
	}

	builder.addSkip();
}

#ifdef DESKTOP_APP_USE_ANGLE
void BuildANGLEOption(SectionBuilder &builder) {
	const auto controller = builder.controller();
	using ANGLE = Ui::GL::ANGLE;

	const auto options = std::vector{
		tr::lng_settings_angle_backend_auto(tr::now),
		tr::lng_settings_angle_backend_d3d11(tr::now),
		tr::lng_settings_angle_backend_d3d9(tr::now),
		tr::lng_settings_angle_backend_d3d11on12(tr::now),
		tr::lng_settings_angle_backend_disabled(tr::now),
	};
	const auto disabled = int(options.size()) - 1;
	const auto backendIndex = [=] {
		if (Core::App().settings().disableOpenGL()) {
			return disabled;
		} else switch (Ui::GL::CurrentANGLE()) {
		case ANGLE::Auto: return 0;
		case ANGLE::D3D11: return 1;
		case ANGLE::D3D9: return 2;
		case ANGLE::D3D11on12: return 3;
		}
		Unexpected("Ui::GL::CurrentANGLE value in BuildANGLEOption.");
	}();

	builder.addButton({
		.id = u"advanced/angle_backend"_q,
		.title = tr::lng_settings_angle_backend(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(options[backendIndex]),
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				const auto save = [=](int index) {
					if (index == backendIndex) {
						return;
					}
					const auto confirmed = [=] {
						const auto nowDisabled = (index == disabled);
						if (!nowDisabled) {
							Ui::GL::ChangeANGLE([&] {
								switch (index) {
								case 0: return ANGLE::Auto;
								case 1: return ANGLE::D3D11;
								case 2: return ANGLE::D3D9;
								case 3: return ANGLE::D3D11on12;
								}
								Unexpected("Index in BuildANGLEOption.");
							}());
						}
						const auto wasDisabled = (backendIndex == disabled);
						if (nowDisabled != wasDisabled) {
							Core::App().settings().setDisableOpenGL(nowDisabled);
							Local::writeSettings();
						}
						Core::Restart();
					};
					controller->show(Ui::MakeConfirmBox({
						.text = tr::lng_settings_need_restart(),
						.confirmed = confirmed,
						.confirmText = tr::lng_settings_restart_now(),
					}));
				};
				SingleChoiceBox(box, {
					.title = tr::lng_settings_angle_backend(),
					.options = options,
					.initialSelection = backendIndex,
					.callback = save,
				});
			}));
		},
		.keywords = { u"angle"_q, u"opengl"_q, u"d3d"_q, u"graphics"_q },
	});
}
#else
void BuildOpenGLOption(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto openglGate = std::make_shared<rpl::event_stream<bool>>();
	const auto opengl = builder.addButton({
		.id = u"advanced/opengl"_q,
		.title = tr::lng_settings_enable_opengl(),
		.st = &st::settingsButtonNoIcon,
		.toggled = openglGate->events_starting_with(
			!Core::App().settings().disableOpenGL()),
		.keywords = { u"opengl"_q, u"graphics"_q, u"gpu"_q },
	});

	if (opengl) {
		opengl->toggledValue(
		) | rpl::filter([](bool enabled) {
			return (enabled == Core::App().settings().disableOpenGL());
		}) | rpl::on_next([=](bool enabled) {
			const auto confirmed = crl::guard(opengl, [=] {
				if (enabled && !DeltaTelGlProbeAllowsEnable()) {
					openglGate->fire(false);
					controller->show(Ui::MakeConfirmBox({
						.text = "OpenGL 4.3 could not be started, so it stays off.",
						.confirmed = [=](Fn<void()> close) { close(); },
						.confirmText = "OK",
					}));
					return;
				}
				Core::App().settings().setDisableOpenGL(!enabled);
				Local::writeSettings();
				Core::Restart();
			});
			controller->show(Ui::MakeConfirmBox({
				.text = tr::lng_settings_need_restart(),
				.confirmed = confirmed,
				.confirmText = tr::lng_settings_restart_now(),
			}));
		}, opengl->lifetime());
	}
}
#endif

void BuildPerformanceSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/performance"_q,
		.title = tr::lng_settings_performance(),
		.keywords = { u"performance"_q, u"power"_q, u"graphics"_q, u"hardware"_q },
	});

	builder.addButton({
		.id = u"advanced/power_saving"_q,
		.title = tr::lng_settings_power_menu(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->window().show(Box(PowerSavingBox, PowerSaving::Flags()));
		},
		.keywords = { u"power"_q, u"saving"_q, u"battery"_q, u"animation"_q },
	});

	const auto hwAccel = builder.addButton({
		.id = u"advanced/hw_accel"_q,
		.title = tr::lng_settings_enable_hwaccel(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(
			Core::App().settings().hardwareAcceleratedVideo()),
		.keywords = { u"hardware"_q, u"acceleration"_q, u"video"_q },
	});

	if (hwAccel) {
		hwAccel->toggledValue(
		) | rpl::filter([](bool enabled) {
			return (enabled !=
				Core::App().settings().hardwareAcceleratedVideo());
		}) | rpl::on_next([=](bool enabled) {
			Core::App().settings().setHardwareAcceleratedVideo(enabled);
			Core::App().saveSettingsDelayed();
		}, hwAccel->lifetime());
	}

#ifdef DESKTOP_APP_USE_ANGLE
	BuildANGLEOption(builder);
#else
	if constexpr (!Platform::IsMac()) {
		BuildOpenGLOption(builder);
	}
#endif

	builder.addSkip();
}

void BuildSpellcheckerSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto session = builder.session();
	const auto settings = &Core::App().settings();
	const auto isSystem = Platform::Spellchecker::IsSystemSpellchecker();

	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/spellchecker"_q,
		.title = tr::lng_settings_spellchecker(),
		.keywords = { u"spellcheck"_q, u"spelling"_q, u"dictionary"_q },
	});

	const auto spellchecker = builder.addButton({
		.id = u"advanced/spellchecker_toggle"_q,
		.title = isSystem
			? tr::lng_settings_system_spellchecker()
			: tr::lng_settings_custom_spellchecker(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(settings->spellcheckerEnabled()),
		.keywords = { u"spellcheck"_q, u"spelling"_q, u"dictionary"_q },
	});

	if (spellchecker) {
		spellchecker->toggledValue(
		) | rpl::filter([=](bool enabled) {
			return (enabled != settings->spellcheckerEnabled());
		}) | rpl::on_next([=](bool enabled) {
			settings->setSpellcheckerEnabled(enabled);
			Core::App().saveSettingsDelayed();
		}, spellchecker->lifetime());
	}

	if (!isSystem) {
		builder.scope([&] {
			const auto autoDownload = builder.addButton({
				.id = u"advanced/auto_download_dictionaries"_q,
				.title = tr::lng_settings_auto_download_dictionaries(),
				.st = &st::settingsButtonNoIcon,
				.toggled = rpl::single(settings->autoDownloadDictionaries()),
				.keywords = { u"dictionary"_q, u"download"_q, u"spellcheck"_q },
			});

			if (autoDownload) {
				autoDownload->toggledValue(
				) | rpl::filter([=](bool enabled) {
					return (enabled != settings->autoDownloadDictionaries());
				}) | rpl::on_next([=](bool enabled) {
					settings->setAutoDownloadDictionaries(enabled);
					Core::App().saveSettingsDelayed();
				}, autoDownload->lifetime());
			}

			builder.addButton({
				.id = u"advanced/manage_dictionaries"_q,
				.title = tr::lng_settings_manage_dictionaries(),
				.st = &st::settingsButtonNoIcon,
				.label = Spellchecker::ButtonManageDictsState(session),
				.onClick = [=] {
					controller->show(Box<Ui::ManageDictionariesBox>(session));
				},
				.keywords = { u"dictionary"_q, u"manage"_q, u"spellcheck"_q },
			});
		}, spellchecker ? spellchecker->toggledValue() : nullptr);
	}

	builder.addSkip();
}

void ShowDownloadProgress(
		not_null<rpl::event_stream<QString>*> texts,
		not_null<rpl::event_stream<bool>*> downloading,
		int64 ready,
		int64 total,
		bool preferPercent) {
	const auto formatted = [&] {
		if (!preferPercent) {
			return Ui::FormatDownloadText(ready, total);
		}
		const auto percent = (total > 0)
			? std::clamp((ready * 100) / float64(total), 0., 100.)
			: 0.;
		auto result = QString::number(percent, 'f', 2);
		if (result.contains('.')) {
			while (result.endsWith('0')) {
				result.chop(1);
			}
			if (result.endsWith('.')) {
				result.chop(1);
			}
		}
		return result + '%';
	}();
	texts->fire(tr::lng_settings_downloading_update(
		tr::now,
		lt_progress,
		formatted));
	downloading->fire(true);
}

void SetDefaultStatus(
		const Core::UpdateChecker &checker,
		not_null<rpl::event_stream<QString>*> texts,
		not_null<rpl::event_stream<bool>*> downloading,
		not_null<Ui::SettingsButton*> update,
		const QString &version) {
	using State = Core::UpdateChecker::State;
	const auto state = checker.state();
	switch (state) {
	case State::Download:
		ShowDownloadProgress(
			texts,
			downloading,
			checker.already(),
			checker.size(),
			checker.percent());
		break;
	case State::Ready:
		texts->fire(tr::lng_settings_update_ready(tr::now));
		update->show();
		break;
	default:
		texts->fire_copy(version);
		break;
	}
}

void SubscribeToUpdateChecker(
		const Core::UpdateChecker &checker,
		not_null<Ui::SlideWrap<Ui::VerticalLayout>*> options,
		not_null<rpl::event_stream<QString>*> texts,
		not_null<rpl::event_stream<bool>*> downloading,
		not_null<Ui::SettingsButton*> update) {
	checker.checking() | rpl::on_next([=] {
		options->setAttribute(Qt::WA_TransparentForMouseEvents);
		texts->fire(tr::lng_settings_update_checking(tr::now));
		downloading->fire(false);
	}, options->lifetime());
	checker.isLatest() | rpl::on_next([=] {
		options->setAttribute(Qt::WA_TransparentForMouseEvents, false);
		texts->fire(tr::lng_settings_latest_installed(tr::now));
		downloading->fire(false);
	}, options->lifetime());
	checker.progress(
	) | rpl::on_next([=](Core::UpdateChecker::Progress progress) {
		ShowDownloadProgress(
			texts,
			downloading,
			progress.already,
			progress.size,
			progress.percent);
	}, options->lifetime());
	checker.failed() | rpl::on_next([=] {
		options->setAttribute(Qt::WA_TransparentForMouseEvents, false);
		texts->fire(tr::lng_settings_update_fail(tr::now));
		downloading->fire(false);
	}, options->lifetime());
	checker.ready() | rpl::on_next([=] {
		options->setAttribute(Qt::WA_TransparentForMouseEvents, false);
		texts->fire(tr::lng_settings_update_ready(tr::now));
		update->show();
		downloading->fire(false);
	}, options->lifetime());
}

void BuildDeltaUpdateSection(SectionBuilder &builder, bool atTop) {
	const auto container = builder.container();
	const auto controller = builder.controller();
	auto &updater = Delta::Updater::Instance();

	if (!atTop) {
		builder.addDivider();
	}
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/version"_q,
		.title = tr::lng_settings_version_info(),
		.keywords = { u"version"_q, u"update"_q, u"check"_q, u"github"_q },
	});

	const auto formatStatus = [](const Delta::UpdateStatus &s) -> QString {
		using State = Delta::UpdateState;
		switch (s.state) {
		case State::Checking:
			return tr::lng_settings_update_checking(tr::now);
		case State::UpToDate:
			return tr::lng_settings_latest_installed(tr::now);
		case State::Downloading: {
			if (s.totalBytes > 0) {
				const auto mbDone = s.downloadedBytes / (1024. * 1024.);
				const auto mbTotal = s.totalBytes / (1024. * 1024.);
				return u"Downloading %1 — %2% (%3 / %4 MB)…"_q
					.arg(s.latestVersion)
					.arg(s.percent)
					.arg(QString::number(mbDone, 'f', 1))
					.arg(QString::number(mbTotal, 'f', 1));
			}
			return u"Downloading %1…"_q.arg(s.latestVersion);
		}
		case State::Ready:
			return u"Update %1 is ready to install."_q.arg(s.latestVersion);
		case State::Failed:
			return s.error.isEmpty()
				? tr::lng_settings_update_fail(tr::now)
				: s.error;
		case State::Idle:
		default:
			return u"Current version %1"_q.arg(s.currentVersion);
		}
	};

	const auto toggle = builder.addButton({
		.id = u"advanced/auto_update"_q,
		.title = tr::lng_settings_update_automatically(),
		.st = &st::settingsUpdateToggle,
		.toggled = rpl::single(updater.autoUpdateEnabled()),
		.keywords = { u"update"_q, u"automatic"_q, u"version"_q },
	});

	if (toggle) {
		const auto label = Ui::CreateChild<Ui::FlatLabel>(
			toggle,
			updater.statusValue() | rpl::map(formatStatus),
			st::settingsUpdateState);
		rpl::combine(
			toggle->widthValue(),
			label->widthValue()
		) | rpl::on_next([=] {
			label->moveToLeft(
				st::settingsUpdateStatePosition.x(),
				st::settingsUpdateStatePosition.y());
		}, label->lifetime());
		label->setAttribute(Qt::WA_TransparentForMouseEvents);

		toggle->toggledValue(
		) | rpl::skip(1) | rpl::on_next([](bool enabled) {
			Delta::Updater::Instance().setAutoUpdateEnabled(enabled);
		}, toggle->lifetime());
	}

	const auto installBeta = builder.addButton({
		.id = u"advanced/install_beta"_q,
		.title = tr::lng_settings_install_beta(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(updater.includePrereleases()),
		.keywords = { u"beta"_q, u"prerelease"_q, u"update"_q, u"version"_q },
	});
	if (installBeta) {
		installBeta->toggledValue(
		) | rpl::skip(1) | rpl::on_next([](bool include) {
			Delta::Updater::Instance().setIncludePrereleases(include);
		}, installBeta->lifetime());
	}

	const auto check = builder.addButton({
		.id = u"advanced/check_update"_q,
		.title = tr::lng_settings_check_now(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [] {
			Delta::Updater::Instance().checkNow(true);
		},
		.keywords = { u"check"_q, u"update"_q, u"version"_q },
	});

	if (check && container) {
		const auto updateBtn = Ui::CreateChild<Ui::SettingsButton>(
			check,
			rpl::single(u"Restart to Update Deltagram"_q),
			st::settingsUpdate);
		updateBtn->hide();

		check->sizeValue(
		) | rpl::on_next([=](QSize size) {
			updateBtn->setGeometry(0, 0, size.width(), size.height());
		}, updateBtn->lifetime());

		const auto weakController = base::make_weak(controller);
		updateBtn->setClickedCallback([=] {
			QString err;
			if (!Delta::Updater::Instance().installAndRestart(&err)
				&& !err.isEmpty()
				&& weakController) {
				weakController->showToast(err);
			}
		});

		updater.statusValue(
		) | rpl::on_next([=](const Delta::UpdateStatus &s) {
			const auto ready = (s.state == Delta::UpdateState::Ready);
			const auto busy = (s.state == Delta::UpdateState::Checking
				|| s.state == Delta::UpdateState::Downloading);
			updateBtn->setVisible(ready);
			check->setAttribute(Qt::WA_TransparentForMouseEvents, busy);
		}, check->lifetime());
	}

	builder.addSkip();
}

void ShowCoreSwitcherBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Core Engine"_q));
		box->setWidth(st::boxWideWidth);

		auto &mgr = Delta::CoreManager::Instance();
		const auto active = mgr.activeCore();

		struct ModalState {
			Delta::CoreKind selectedKind = Delta::CoreKind::Chatmail;
			std::vector<Delta::CoreRelease> releases;
			int selectedReleaseIndex = -1;
			bool fetching = false;
			QString fetchError;
			bool downloading = false;
			bool verifying = false;
			bool awaitingActivate = false;
			QString customBinaryPath;
			QString customVerifiedPath;
			QString customDetectedVersion;
			QString customError;
			bool indeterminate = false;
			qreal indeterminatePhase = 0.0;
			rpl::variable<QString> cancelBtnText = u"Cancel"_q;
			rpl::event_stream<> uiChanged;
		};
		const auto state = box->lifetime().make_state<ModalState>();
		state->selectedKind = active.kind;
		if (active.kind == Delta::CoreKind::Custom) {
			state->customBinaryPath = active.binaryPath;
			state->customVerifiedPath = active.binaryPath;
			state->customDetectedVersion = active.version;
		}

		const auto content = box->verticalLayout();
		content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Choose which Core backend and release version Deltagram should run."_q,
				st::boxLabel),
			st::boxRowPadding);

		Ui::AddSkip(content, st::defaultVerticalListSkip);

		// Core flavor cards with official icons
		const auto addCoreCard = [&](Delta::CoreKind kind) {
			const auto row = content->add(
				object_ptr<Ui::AbstractButton>(content),
				QMargins(st::boxRowPadding.left(), 4, st::boxRowPadding.right(), 4));
			row->resize(row->width(), 60);
			row->setCursor(style::cur_pointer);

			const auto icon = Delta::CoreIconImage(kind, 34);
			row->paintRequest() | rpl::on_next([=](QRect clip) {
				QPainter p(row);
				auto hq = PainterHighQualityEnabler(p);
				const auto selected = (state->selectedKind == kind);
				const auto r = row->rect().adjusted(1, 1, -1, -1);
				p.setBrush(selected
					? st::windowBgOver
					: (row->isOver() ? st::windowBgRipple : st::boxBg));
				p.setPen(QPen(
					selected ? st::windowBgActive->c : st::shadowFg->c,
					selected ? 2. : 1.));
				p.drawRoundedRect(r, 10, 10);

				// Radio circle on right
				const auto radioR = 9;
				const auto radioCenter = QPoint(r.right() - 22, r.center().y());
				p.setPen(QPen(
					selected ? st::windowBgActive->c : st::windowSubTextFg->c,
					2.));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(radioCenter, radioR, radioR);
				if (selected) {
					p.setPen(Qt::NoPen);
					p.setBrush(st::windowBgActive);
					p.drawEllipse(radioCenter, 4, 4);
				}

				// Core icon
				const auto iconLeft = r.left() + 14;
				const auto iconTop = (row->height() - 34) / 2;
				if (!icon.isNull()) {
					p.drawImage(QRect(iconLeft, iconTop, 34, 34), icon);
				}

				// Title & subtitle
				const auto textLeft = iconLeft + 46;
				const auto textW = std::max(40, (radioCenter.x() - 18) - textLeft);
				p.setPen(st::windowFg);
				p.setFont(st::semiboldFont);
				p.drawText(
					QRect(textLeft, 10, textW, 20),
					Qt::AlignVCenter | Qt::AlignLeft,
					Delta::CoreDisplayName(kind));
				p.setPen(kind == Delta::CoreKind::Madcore
					? st::attentionButtonFg
					: st::windowSubTextFg);
				p.setFont(st::normalFont);
				p.drawText(
					QRect(textLeft, 31, textW, 18),
					Qt::AlignVCenter | Qt::AlignLeft,
					Delta::CoreSubtitle(kind));
			}, row->lifetime());

			state->uiChanged.events() | rpl::on_next([=] {
				row->update();
			}, row->lifetime());

			return row;
		};

		const auto chatmailCard = addCoreCard(Delta::CoreKind::Chatmail);
		const auto madcoreCard = addCoreCard(Delta::CoreKind::Madcore);
		const auto customCard = addCoreCard(Delta::CoreKind::Custom);

		Ui::AddSkip(content, st::defaultVerticalListSkip * 2);
		const auto releasesTitle = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Version (from GitHub Releases)"_q,
				st::defaultSubsectionTitle),
			QMargins(st::boxRowPadding.left(), 0, st::boxRowPadding.right(), 6));

		const auto versionsStatus = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Loading versions from GitHub..."_q,
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto versionsWrap = content->add(
			object_ptr<Ui::VerticalLayout>(content),
			QMargins(st::boxRowPadding.left(), 0, st::boxRowPadding.right(), 0));

		// Custom local binary picker section
		const auto customWrap = content->add(
			object_ptr<Ui::VerticalLayout>(content),
			QMargins(st::boxRowPadding.left(), 0, st::boxRowPadding.right(), 0));
		customWrap->add(
			object_ptr<Ui::FlatLabel>(
				customWrap,
				u"Local Core Binary"_q,
				st::defaultSubsectionTitle),
			QMargins(0, 0, 0, 6));
		const auto customPathLabel = customWrap->add(
			object_ptr<Ui::FlatLabel>(
				customWrap,
				state->customBinaryPath.isEmpty()
					? u"No binary selected yet. Choose an executable deltachat-rpc-server binary."_q
					: state->customBinaryPath,
				st::boxDividerLabel),
			QMargins(0, 0, 0, 8));
		const auto chooseBinaryBtn = customWrap->add(
			object_ptr<Ui::RoundButton>(
				customWrap,
				rpl::single(u"Choose Binary…"_q),
				st::defaultLightButton),
			QMargins(0, 0, 0, 8));
		const auto customStatusLabel = customWrap->add(
			object_ptr<Ui::FlatLabel>(
				customWrap,
				QString(),
				st::boxDividerLabel),
			QMargins(0, 0, 0, 4));
		customStatusLabel->hide();
		customWrap->hide();

		const auto refreshCustomUi = [=] {
			customPathLabel->setText(state->customBinaryPath.isEmpty()
				? u"No binary selected yet. Choose an executable deltachat-rpc-server binary."_q
				: state->customBinaryPath);
			if (!state->customError.isEmpty()) {
				customStatusLabel->setText(state->customError);
				customStatusLabel->show();
			} else if (!state->customDetectedVersion.isEmpty()) {
				customStatusLabel->setText(
					u"Detected Core version: %1"_q.arg(state->customDetectedVersion));
				customStatusLabel->show();
			} else {
				customStatusLabel->hide();
			}
			customWrap->resizeToWidth(box->width()
				- st::boxRowPadding.left()
				- st::boxRowPadding.right());
		};

		// Progress bar + status area
		Ui::AddSkip(content, st::defaultVerticalListSkip);
		const auto progressLabel = content->add(
			object_ptr<Ui::FlatLabel>(content, QString(), st::boxDividerLabel),
			st::boxRowPadding);
		progressLabel->hide();

		const auto progressBar = content->add(
			object_ptr<Ui::RpWidget>(content),
			QMargins(st::boxRowPadding.left(), 6, st::boxRowPadding.right(), 6));
		progressBar->resize(progressBar->width(), 8);
		progressBar->hide();

		const auto progressVal = box->lifetime().make_state<int>(0);
		const auto animTimer = box->lifetime().make_state<QTimer>();
		animTimer->setInterval(16);
		QObject::connect(animTimer, &QTimer::timeout, progressBar, [=] {
			state->indeterminatePhase += 0.025;
			if (state->indeterminatePhase > 1.35) {
				state->indeterminatePhase = -0.35;
			}
			progressBar->update();
		});

		progressBar->paintRequest() | rpl::on_next([=](QRect) {
			QPainter p(progressBar);
			auto hq = PainterHighQualityEnabler(p);
			const auto r = progressBar->rect();
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(r, 4, 4);
			if (state->indeterminate) {
				const auto segW = std::max(36, r.width() / 3);
				const auto startX = int(std::round(state->indeterminatePhase * r.width()));
				auto fill = QRect(startX, r.top(), segW, r.height()).intersected(r);
				if (!fill.isEmpty()) {
					p.setBrush(st::windowBgActive);
					p.drawRoundedRect(fill, 4, 4);
				}
				return;
			}
			const auto pct = std::clamp(*progressVal, 0, 100);
			if (pct > 0) {
				auto fill = r;
				fill.setWidth(std::max(8, (r.width() * pct) / 100));
				p.setBrush(st::windowBgActive);
				p.drawRoundedRect(fill, 4, 4);
			}
		}, progressBar->lifetime());

		const auto weakBox = base::make_weak(box.get());
		const auto weakController = base::make_weak(controller);

		const auto syncBusyLock = [=] {
			const auto busy = state->downloading || state->verifying;
			if (weakBox) {
				box->setCloseByOutsideClick(!busy);
				box->setCloseByEscape(!busy);
			}
			state->cancelBtnText = busy ? u"Stop"_q : u"Cancel"_q;
			if (state->indeterminate && busy) {
				if (!animTimer->isActive()) {
					animTimer->start();
				}
			} else {
				animTimer->stop();
			}
		};

		box->lifetime().add([=] {
			Delta::CoreManager::Instance().cancelVerify();
		});

		const auto startCustomVerify = [=](const QString &path, bool activateAfter) {
			state->customBinaryPath = path;
			state->customVerifiedPath.clear();
			state->customDetectedVersion.clear();
			state->customError.clear();
			state->verifying = true;
			state->indeterminate = true;
			state->indeterminatePhase = -0.35;
			syncBusyLock();
			refreshCustomUi();

			progressLabel->setText(u"Verifying Core binary…"_q);
			progressLabel->show();
			progressBar->show();
			progressBar->update();

			Delta::CoreManager::Instance().verifyLocalBinaryAsync(
				path,
				[=](bool ok, QString detectedVer, QString verifyErr) {
					if (!weakBox) {
						return;
					}
					state->verifying = false;
					state->indeterminate = false;
					syncBusyLock();
					progressBar->hide();
					progressLabel->hide();

					if (ok) {
						const auto absPath = QFileInfo(path).absoluteFilePath();
						const auto ver = detectedVer.isEmpty()
							? QFileInfo(absPath).fileName()
							: detectedVer;
						state->customVerifiedPath = absPath;
						state->customDetectedVersion = ver;
						state->customError.clear();
						refreshCustomUi();
						if (activateAfter) {
							QString actErr;
							if (!Delta::CoreManager::Instance().activateAndRestart(
									Delta::CoreKind::Custom,
									ver,
									absPath,
									&actErr)
								&& !actErr.isEmpty()
								&& weakController) {
								weakController->showToast(actErr);
							}
						}
					} else {
						state->customError = verifyErr;
						refreshCustomUi();
						if (activateAfter && weakController && !verifyErr.isEmpty()) {
							weakController->showToast(verifyErr);
						}
					}
				});
		};

		chooseBinaryBtn->setClickedCallback([=] {
			if (state->downloading || state->verifying) {
				return;
			}
#ifdef Q_OS_WIN
			const auto filter = u"Core binary (*.exe);;All files (*)"_q;
#else // Q_OS_WIN
			const auto filter = u"All files (*)"_q;
#endif // !Q_OS_WIN
			FileDialog::GetOpenPath(
				box.get(),
				u"Choose deltachat-rpc-server binary"_q,
				filter,
				[=](const FileDialog::OpenResult &result) {
					if (!weakBox || result.paths.isEmpty()) {
						return;
					}
					startCustomVerify(result.paths.front(), false);
				});
		});

		const auto rebuildVersionList = [=] {
			while (versionsWrap->count() > 0) {
				delete versionsWrap->widgetAt(0);
			}
			if (state->fetching) {
				versionsStatus->setText(u"Loading versions from GitHub..."_q);
				versionsStatus->show();
				return;
			}
			if (!state->fetchError.isEmpty()) {
				versionsStatus->setText(state->fetchError);
				versionsStatus->show();
				return;
			}
			if (state->releases.empty()) {
				versionsStatus->setText(u"No compatible releases found."_q);
				versionsStatus->show();
				return;
			}
			versionsStatus->hide();
			const auto group = std::make_shared<Ui::RadiobuttonGroup>(
				std::max(0, state->selectedReleaseIndex));
			group->setChangedCallback([=](int value) {
				state->selectedReleaseIndex = value;
			});
			const auto limit = std::min<int>(int(state->releases.size()), 8);
			for (auto i = 0; i < limit; ++i) {
				const auto &rel = state->releases[i];
				auto label = rel.tag;
				if (rel.sizeBytes > 0) {
					const auto mb = rel.sizeBytes / (1024. * 1024.);
					label += u"  (%1 MB)"_q.arg(QString::number(mb, 'f', 1));
				}
				if (rel.prerelease) {
					label += u"  · pre-release"_q;
				}
				versionsWrap->add(
					object_ptr<Ui::Radiobutton>(
						versionsWrap,
						group,
						i,
						label,
						st::defaultBoxCheckbox),
					QMargins(0, 4, 0, 4));
			}
			versionsWrap->resizeToWidth(box->width()
				- st::boxRowPadding.left()
				- st::boxRowPadding.right());
		};

		const auto loadForKind = [=](Delta::CoreKind kind) {
			state->selectedKind = kind;
			state->uiChanged.fire({});
			const auto isCustomMode = (kind == Delta::CoreKind::Custom);
			releasesTitle->setVisible(!isCustomMode);
			versionsWrap->setVisible(!isCustomMode);
			customWrap->setVisible(isCustomMode);
			if (isCustomMode) {
				versionsStatus->hide();
				state->fetching = false;
				refreshCustomUi();
				return;
			}

			state->releases.clear();
			state->selectedReleaseIndex = -1;
			state->fetching = true;
			state->fetchError.clear();
			rebuildVersionList();

			const auto weakBox = base::make_weak(box.get());
			Delta::CoreManager::Instance().fetchReleases(
				kind,
				[=](std::vector<Delta::CoreRelease> list, QString err) {
					if (!weakBox || state->selectedKind != kind) {
						return;
					}
					state->fetching = false;
					state->fetchError = err;
					state->releases = std::move(list);
					state->selectedReleaseIndex = state->releases.empty() ? -1 : 0;
					rebuildVersionList();
				});
		};

		chatmailCard->setClickedCallback([=] {
			if (!state->downloading && !state->verifying && state->selectedKind != Delta::CoreKind::Chatmail) {
				loadForKind(Delta::CoreKind::Chatmail);
			}
		});
		madcoreCard->setClickedCallback([=] {
			if (!state->downloading && !state->verifying && state->selectedKind != Delta::CoreKind::Madcore) {
				loadForKind(Delta::CoreKind::Madcore);
			}
		});
		customCard->setClickedCallback([=] {
			if (!state->downloading && !state->verifying && state->selectedKind != Delta::CoreKind::Custom) {
				loadForKind(Delta::CoreKind::Custom);
			}
		});

		const auto performActivate = [=](
				Delta::CoreKind kind,
				const QString &version,
				const QString &binaryPath) {
			const auto doSwitch = [=] {
				QString err;
				if (!Delta::CoreManager::Instance().activateAndRestart(
						kind,
						version,
						binaryPath,
						&err)
					&& !err.isEmpty()
					&& weakController) {
					weakController->showToast(err);
				}
			};
			if (kind == Delta::CoreKind::Madcore) {
				if (!weakController) {
					return;
				}
				weakController->show(Ui::MakeConfirmBox({
					.text = u"Security Warning\n\nMadcore (%1) is an experimental performance fork and has NOT been security tested or audited.\n\nDo you want to replace Deltagram's core with Madcore and restart now?"_q.arg(version),
					.confirmed = [=](Fn<void()> close) {
						close();
						doSwitch();
					},
					.confirmText = u"Switch & Restart"_q,
					.confirmStyle = &st::attentionBoxButton,
				}));
			} else {
				doSwitch();
			}
		};

		mgr.downloadStatusValue() | rpl::on_next([=](const Delta::CoreDownloadStatus &s) {
			if (!weakBox) {
				return;
			}
			using S = Delta::CoreDownloadState;
			state->downloading = (s.state == S::Downloading || s.state == S::Verifying);
			state->indeterminate = (s.state == S::Verifying);
			syncBusyLock();
			if (s.state == S::Downloading) {
				*progressVal = s.percent;
				progressBar->show();
				progressBar->update();
				if (s.totalBytes > 0) {
					const auto mbDone = s.downloadedBytes / (1024. * 1024.);
					const auto mbTotal = s.totalBytes / (1024. * 1024.);
					progressLabel->setText(u"Downloading %1 %2 — %3% (%4 / %5 MB)…"_q
						.arg(Delta::CoreDisplayName(s.kind))
						.arg(s.version)
						.arg(s.percent)
						.arg(QString::number(mbDone, 'f', 1))
						.arg(QString::number(mbTotal, 'f', 1)));
				} else {
					progressLabel->setText(u"Downloading %1 %2…"_q
						.arg(Delta::CoreDisplayName(s.kind))
						.arg(s.version));
				}
				progressLabel->show();
			} else if (s.state == S::Verifying) {
				*progressVal = 100;
				progressBar->show();
				progressBar->update();
				progressLabel->setText(u"Verifying %1 %2 binary…"_q
					.arg(Delta::CoreDisplayName(s.kind))
					.arg(s.version));
				progressLabel->show();
			} else if (s.state == S::Ready) {
				*progressVal = 100;
				progressBar->show();
				progressBar->update();
				progressLabel->setText(u"%1 %2 verified and ready."_q
					.arg(Delta::CoreDisplayName(s.kind))
					.arg(s.version));
				progressLabel->show();
				if (state->awaitingActivate) {
					state->awaitingActivate = false;
					performActivate(s.kind, s.version, s.readyBinaryPath);
				}
			} else if (s.state == S::Failed) {
				state->awaitingActivate = false;
				progressBar->hide();
				progressLabel->setText(s.error.isEmpty() ? u"Download failed."_q : s.error);
				progressLabel->show();
			} else {
				progressBar->hide();
				progressLabel->hide();
			}
		}, box->lifetime());

		if (active.isCustom) {
			box->addLeftButton(rpl::single(u"Use Built-in"_q), [=] {
				if (state->downloading || state->verifying) {
					return;
				}
				QString err;
				if (!Delta::CoreManager::Instance().resetToBundledAndRestart(&err)
					&& !err.isEmpty()
					&& weakController) {
					weakController->showToast(err);
				}
			});
		}

		box->addButton(rpl::single(u"Switch & Restart"_q), [=] {
			if (state->downloading || state->verifying) {
				return;
			}
			if (state->selectedKind == Delta::CoreKind::Custom) {
				if (state->customBinaryPath.isEmpty()) {
					if (weakController) {
						weakController->showToast(u"Please choose a Core binary first."_q);
					}
					return;
				}
				const auto absPath = QFileInfo(state->customBinaryPath).absoluteFilePath();
				if (state->customVerifiedPath == absPath && !state->customDetectedVersion.isEmpty()) {
					performActivate(
						Delta::CoreKind::Custom,
						state->customDetectedVersion,
						absPath);
					return;
				}
				startCustomVerify(absPath, true);
				return;
			}
			if (state->selectedReleaseIndex < 0
				|| state->selectedReleaseIndex >= int(state->releases.size())) {
				if (weakController) {
					weakController->showToast(u"Please wait for versions to load first."_q);
				}
				return;
			}
			const auto rel = state->releases[state->selectedReleaseIndex];
			state->awaitingActivate = true;
			Delta::CoreManager::Instance().downloadAndPrepare(rel);
		});
		box->addButton(state->cancelBtnText.value(), [=] {
			if (state->verifying) {
				Delta::CoreManager::Instance().cancelVerify();
				state->verifying = false;
				state->indeterminate = false;
				syncBusyLock();
				progressBar->hide();
				progressLabel->hide();
				state->customError = u"Verification stopped."_q;
				refreshCustomUi();
				return;
			}
			if (state->downloading) {
				state->awaitingActivate = false;
				Delta::CoreManager::Instance().cancelDownload();
				state->downloading = false;
				state->indeterminate = false;
				syncBusyLock();
				return;
			}
			box->closeBox();
		});

		loadForKind(state->selectedKind);
	}));
}

void BuildDeltaCoreSection(SectionBuilder &builder) {
	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/core_engine"_q,
		.title = rpl::single(u"Core engine"_q),
		.keywords = { u"core"_q, u"chatmail"_q, u"madcore"_q, u"engine"_q, u"rpc"_q },
	});

	builder.add([](const WidgetContext &ctx) {
		const auto controller = ctx.controller;
		auto row = object_ptr<Ui::AbstractButton>(ctx.container);
		const auto raw = row.data();
		raw->resize(raw->width(), 58);
		raw->setCursor(style::cur_pointer);

		auto &mgr = Delta::CoreManager::Instance();
		const auto currentInfo = raw->lifetime().make_state<Delta::ActiveCoreInfo>(
			mgr.activeCore());
		const auto currentIcon = raw->lifetime().make_state<QImage>(
			Delta::CoreIconImage(currentInfo->kind, 32));
		const auto updateRowHeight = [=] {
			const auto h = (currentInfo->kind == Delta::CoreKind::Madcore
				|| currentInfo->kind == Delta::CoreKind::Custom) ? 74 : 58;
			raw->resize(raw->width(), h);
		};
		updateRowHeight();

		mgr.activeCoreValue() | rpl::on_next([=](const Delta::ActiveCoreInfo &info) {
			*currentInfo = info;
			*currentIcon = Delta::CoreIconImage(info.kind, 32);
			updateRowHeight();
			raw->update();
		}, raw->lifetime());

		raw->paintRequest() | rpl::on_next([=](QRect clip) {
			QPainter p(raw);
			p.fillRect(clip, raw->isOver() ? st::windowBgOver : st::windowBg);

			const auto iconLeft = st::settingsButtonNoIcon.padding.left();
			const auto iconTop = (raw->height() - 32) / 2;
			if (!currentIcon->isNull()) {
				p.drawImage(QRect(iconLeft, iconTop, 32, 32), *currentIcon);
			}

			const auto rightPad = st::settingsButtonNoIcon.padding.right();
			const auto actionText = u"Change"_q;
			p.setFont(st::semiboldFont);
			const auto actionW = st::semiboldFont->width(actionText);
			p.setPen(st::windowActiveTextFg);
			p.drawText(
				QRect(raw->width() - rightPad - actionW, 0, actionW, raw->height()),
				Qt::AlignVCenter | Qt::AlignRight,
				actionText);

			const auto textLeft = iconLeft + 44;
			const auto textW = std::max(40, raw->width() - rightPad - actionW - 12 - textLeft);
			p.setPen(st::windowFg);
			p.setFont(st::normalFont);
			p.drawText(
				QRect(textLeft, 10, textW, 20),
				Qt::AlignVCenter | Qt::AlignLeft,
				Delta::CoreDisplayName(currentInfo->kind));

			auto sub = currentInfo->version;
			sub += currentInfo->isCustom ? u" · Custom"_q : u" · Built-in"_q;
			p.setPen(st::windowSubTextFg);
			p.setFont(st::boxDividerLabel.style.font);
			p.drawText(
				QRect(textLeft, 30, textW, 18),
				Qt::AlignVCenter | Qt::AlignLeft,
				p.fontMetrics().elidedText(sub, Qt::ElideRight, textW));

			if (currentInfo->kind == Delta::CoreKind::Madcore) {
				p.setPen(st::attentionButtonFg);
				p.drawText(
					QRect(textLeft, 48, textW, 18),
					Qt::AlignVCenter | Qt::AlignLeft,
					u"Not security tested"_q);
			} else if (currentInfo->kind == Delta::CoreKind::Custom
				&& !currentInfo->binaryPath.isEmpty()) {
				p.setPen(st::windowSubTextFg);
				p.drawText(
					QRect(textLeft, 48, textW, 18),
					Qt::AlignVCenter | Qt::AlignLeft,
					p.fontMetrics().elidedText(
						currentInfo->binaryPath,
						Qt::ElideMiddle,
						textW));
			}
		}, raw->lifetime());

		raw->setClickedCallback([=] {
			ShowCoreSwitcherBox(controller);
		});

		return SectionBuilder::WidgetToAdd{ .widget = std::move(row) };
	}, [] {
		return SearchEntry{
			.id = u"advanced/core_switch"_q,
			.title = u"Core engine (Chatmail / Madcore / Custom Binary)"_q,
			.keywords = { u"core"_q, u"chatmail"_q, u"madcore"_q, u"custom"_q, u"binary"_q, u"switch"_q },
		};
	});

	builder.addSkip();
}

void BuildUpdateSection(SectionBuilder &builder, bool atTop) {
	if (Delta::UsesCoreBackend(builder.session())) {
		BuildDeltaUpdateSection(builder, atTop);
		BuildDeltaCoreSection(builder);
		return;
	}
	if (!HasUpdate()) {
		return;
	}
	const auto container = builder.container();

	if (!atTop) {
		builder.addDivider();
	}
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/version"_q,
		.title = tr::lng_settings_version_info(),
		.keywords = { u"version"_q, u"update"_q, u"check"_q },
	});

	const auto version = tr::lng_settings_current_version(
		tr::now,
		lt_version,
		currentVersionText());

	const auto texts = container
		? Ui::CreateChild<rpl::event_stream<QString>>(container)
		: nullptr;
	const auto downloading = container
		? Ui::CreateChild<rpl::event_stream<bool>>(container)
		: nullptr;

	const auto toggle = builder.addButton({
		.id = u"advanced/auto_update"_q,
		.title = tr::lng_settings_update_automatically(),
		.st = &st::settingsUpdateToggle,
		.toggled = rpl::single(cAutoUpdate()),
		.keywords = { u"update"_q, u"automatic"_q, u"version"_q },
	});

	if (toggle) {
		const auto label = Ui::CreateChild<Ui::FlatLabel>(
			toggle,
			texts->events(),
			st::settingsUpdateState);

		rpl::combine(
			toggle->widthValue(),
			label->widthValue()
		) | rpl::on_next([=] {
			label->moveToLeft(
				st::settingsUpdateStatePosition.x(),
				st::settingsUpdateStatePosition.y());
		}, label->lifetime());
		label->setAttribute(Qt::WA_TransparentForMouseEvents);
	}

	auto optionsShown = rpl::producer<bool>(nullptr);
	if (toggle) {
		Core::UpdateChecker checker;
		optionsShown = rpl::combine(
			toggle->toggledValue(),
			downloading->events_starting_with(
				checker.state() == Core::UpdateChecker::State::Download)
		) | rpl::map([](bool check, bool downloading) {
			return check && !downloading;
		});
	}
	auto options = (Ui::SlideWrap<Ui::VerticalLayout>*)nullptr;
	auto install = (Ui::SettingsButton*)nullptr;
	auto check = (Ui::SettingsButton*)nullptr;
	builder.scope([&] {
		install = (cAlphaVersion()
			|| Core::BuildIsCanary
			|| KSandbox::isInside())
			? nullptr
			: builder.addButton({
				.id = u"advanced/install_beta"_q,
				.title = tr::lng_settings_install_beta(),
				.st = &st::settingsButtonNoIcon,
				.toggled = rpl::single(cInstallBetaVersion()),
				.keywords = { u"beta"_q, u"update"_q, u"version"_q },
			});

		check = builder.addButton({
			.id = u"advanced/check_update"_q,
			.title = tr::lng_settings_check_now(),
			.st = &st::settingsButtonNoIcon,
			.onClick = [] {
				Core::UpdateChecker checker;
				cSetLastUpdateCheck(0);
				checker.start();
			},
			.keywords = { u"check"_q, u"update"_q, u"version"_q },
		});
	}, std::move(optionsShown), [&](auto wrap) {
		options = wrap;
	});

	if (check && container) {
		const auto update = Ui::CreateChild<Ui::SettingsButton>(
			check,
			tr::lng_update_telegram(),
			st::settingsUpdate);
		update->hide();
		check->widthValue() | rpl::on_next([=](int width) {
			update->resizeToWidth(width);
			update->moveToLeft(0, 0);
		}, update->lifetime());

		toggle->toggledValue(
		) | rpl::filter([](bool toggled) {
			return (toggled != cAutoUpdate());
		}) | rpl::on_next([=](bool toggled) {
			cSetAutoUpdate(toggled);
			Local::writeSettings();
			Core::UpdateChecker checker;
			if (cAutoUpdate()) {
				checker.start();
			} else {
				checker.stop();
				SetDefaultStatus(checker, texts, downloading, update, version);
			}
		}, toggle->lifetime());

		if (install) {
			install->toggledValue(
			) | rpl::filter([](bool toggled) {
				return (toggled != cInstallBetaVersion());
			}) | rpl::on_next([=](bool toggled) {
				cSetInstallBetaVersion(toggled);
				Core::Launcher::Instance().writeInstallBetaVersionsSetting();
				Core::UpdateChecker checker;
				checker.stop();
				if (toggled) {
					cSetLastUpdateCheck(0);
				}
				checker.start();
			}, toggle->lifetime());
		}

		Core::UpdateChecker checker;
		SubscribeToUpdateChecker(checker, options, texts, downloading, update);
		SetDefaultStatus(checker, texts, downloading, update, version);

		update->setClickedCallback([] {
			if (!Core::UpdaterDisabled()) {
				Core::checkReadyUpdate();
			}
			Core::Restart();
		});
	}

	builder.addSkip();
	if (atTop) {
		builder.addDivider();
	}
}

void BuildExportSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto session = builder.session();
	const auto showOther = builder.showOther();
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	if (Delta::UsesCoreBackend(session) && Delta::OwnsSession(session)) {
		builder.addButton({
			.id = u"advanced/core-backup"_q,
			.title = tr::lng_delta_backup_export_title(),
			.icon = { &st::menuIconExport },
			.onClick = [=] { Delta::ShowBackupExport(controller); },
			.keywords = { u"backup"_q, u"chatmail"_q, u"restore"_q },
		});
	}

	if (Delta::UsesTelegramBackend(session)) {
		builder.addButton({
			.id = u"advanced/export"_q,
			.title = tr::lng_settings_export_data(),
			.icon = { &st::menuIconExport },
			.onClick = [=] {
				controller->window().hideSettingsAndLayer();
				base::call_delayed(
					st::boxDuration,
					session,
					[=] { Core::App().exportManager().start(session); });
			},
			.keywords = { u"export"_q, u"data"_q, u"backup"_q },
		});
	}

	builder.addButton({
		.id = u"advanced/experimental"_q,
		.title = tr::lng_settings_experimental(),
		.icon = { &st::menuIconExperimental },
		.onClick = [showOther] { showOther(Experimental::Id()); },
		.keywords = { u"experimental"_q, u"beta"_q, u"features"_q },
	});
}

void BuildScreenReaderSection(SectionBuilder &builder) {
	const auto detected = base::ScreenReaderState::Instance()->active();
	const auto disabled = Ui::ScreenReaderModeDisabled();
	if (!detected || !disabled) {
		return;
	}

	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"advanced/screen_reader"_q,
		.title = tr::lng_screen_reader_settings_title(),
		.keywords = { u"screen reader"_q, u"accessibility"_q, u"voiceover"_q },
	});

	const auto toggle = builder.addButton({
		.id = u"advanced/screen_reader_disable"_q,
		.title = tr::lng_screen_reader_settings_disable(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(disabled),
		.keywords = { u"screen reader"_q, u"accessibility"_q },
	});

	if (toggle) {
		toggle->toggledValue(
		) | rpl::filter([=](bool value) {
			return (value != Ui::ScreenReaderModeDisabled());
		}) | rpl::on_next([=](bool value) {
			Core::App().settings().writePref<bool>(
				Core::kScreenReaderModeDisabledKey,
				value);
			Core::App().saveSettingsDelayed();
			Ui::SetScreenReaderModeDisabled(value);
		}, toggle->lifetime());
	}

	builder.addSkip();
}

class Advanced : public Section<Advanced> {
public:
	Advanced(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

void BuildGifSearchSection(SectionBuilder &builder) {
	if (!Delta::UsesCoreBackend(builder.session())) {
		return;
	}
	const auto controller = builder.controller();

	builder.add([controller](const WidgetContext &ctx) {
		const auto container = ctx.container;
		Ui::AddSubsectionTitle(container, rpl::single(u"GIF Search"_q));

		const auto toggle = container->add(
			object_ptr<Ui::SettingsButton>(
				container,
				rpl::single(u"Search GIFs Online"_q),
				st::settingsButtonNoIcon));
		const auto syncToggle = toggle->lifetime().make_state<rpl::event_stream<>>();
		toggle->toggleOn(
			rpl::merge(
				rpl::single(rpl::empty),
				Delta::GifSettingsChanged(),
				syncToggle->events())
			| rpl::map([] {
				return Delta::HasKlipyApiKey() && Delta::GifSearchEnabled();
			}));
		toggle->toggledChanges(
		) | rpl::on_next([=](bool checked) {
			if (checked && !Delta::HasKlipyApiKey()) {
				syncToggle->fire({});
				Delta::ShowKlipyApiKeyBox(controller->uiShow(), [] {
					if (Delta::HasKlipyApiKey()) {
						Delta::SetGifSearchEnabled(true);
					}
				});
				return;
			}
			Delta::SetGifSearchEnabled(checked);
		}, toggle->lifetime());

		auto keyLabel = rpl::single(rpl::empty)
			| rpl::then(Delta::GifSettingsChanged())
			| rpl::map([] {
				const auto masked = Delta::MaskedKlipyApiKey();
				return masked.isEmpty() ? u"Not set"_q : masked;
			});
		AddButtonWithLabel(
			container,
			rpl::single(u"KLIPY API Key"_q),
			std::move(keyLabel),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			Delta::ShowKlipyApiKeyBox(controller->uiShow());
		});

		Ui::AddSkip(container);
		Ui::AddDividerText(
			container,
			rpl::single(u"When enabled, GIF searches, trending requests, and previews are sent to KLIPY only while the GIF tab is open. No account ID or analytics are sent."_q));
		Ui::AddSkip(container);
		return SectionBuilder::WidgetToAdd{};
	}, [] {
		return SearchEntry{
			.id = u"advanced/gif-search"_q,
			.title = u"GIF Search (KLIPY API Key)"_q,
			.keywords = { u"gif"_q, u"klipy"_q, u"api"_q, u"key"_q, u"search"_q },
		};
	});
}

const auto kMeta = BuildHelper({
	.id = Advanced::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_advanced,
	.icon = &st::menuIconManage,
}, [](SectionBuilder &builder) {
	const auto autoUpdate = cAutoUpdate();

	if (!autoUpdate) {
		BuildUpdateSection(builder, true);
	}
	BuildDataStorageSection(builder);
	BuildGifSearchSection(builder);
	BuildAutoDownloadSection(builder);
	BuildWindowTitleSection(builder);
#if !defined Q_OS_WIN && !defined Q_OS_MACOS
	BuildWindowCloseBehaviorSection(builder);
#endif
	BuildSystemIntegrationSection(builder);
	BuildPerformanceSection(builder);
	BuildSpellcheckerSection(builder);
	BuildScreenReaderSection(builder);
	if (autoUpdate) {
		BuildUpdateSection(builder, false);
	}
	BuildExportSection(builder);
});

const SectionBuildMethod kAdvancedSection = kMeta.build;

Advanced::Advanced(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> Advanced::title() {
	return tr::lng_settings_advanced();
}

void Advanced::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kAdvancedSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

void SetupConnectionType(
		not_null<Window::Controller*> controller,
		not_null<::Main::Account*> account,
		not_null<Ui::VerticalLayout*> container) {
	if (Delta::UsesCoreBackend(account)) {
		return;
	}
	const auto connectionType = [=] {
		const auto transport = account->mtp().dctransport();
		if (!Core::App().settings().proxy().isEnabled()) {
			return transport.isEmpty()
				? tr::lng_connection_auto_connecting(tr::now)
				: tr::lng_connection_auto(tr::now, lt_transport, transport);
		} else {
			return transport.isEmpty()
				? tr::lng_connection_proxy_connecting(tr::now)
				: tr::lng_connection_proxy(tr::now, lt_transport, transport);
		}
	};
	const auto button = AddButtonWithLabel(
		container,
		tr::lng_settings_connection_type(),
		rpl::merge(
			Core::App().settings().proxy().connectionTypeChanges(),
			tr::lng_connection_auto_connecting() | rpl::to_empty
		) | rpl::map([=] { return connectionType(); }),
		st::settingsButton,
		{ &st::menuIconNetwork });
	button->addClickHandler([=] {
		controller->show(ProxiesBoxController::CreateOwningBox(account));
	});
}

bool HasUpdate() {
	return !Core::UpdaterDisabled();
}

void SetupUpdate(not_null<Ui::VerticalLayout*> container) {
	if (!HasUpdate()) {
		return;
	}

	const auto texts = Ui::CreateChild<rpl::event_stream<QString>>(
		container.get());
	const auto downloading = Ui::CreateChild<rpl::event_stream<bool>>(
		container.get());
	const auto version = tr::lng_settings_current_version(
		tr::now,
		lt_version,
		currentVersionText());
	const auto toggle = container->add(object_ptr<Button>(
		container,
		tr::lng_settings_update_automatically(),
		st::settingsUpdateToggle));
	const auto label = Ui::CreateChild<Ui::FlatLabel>(
		toggle,
		texts->events(),
		st::settingsUpdateState);

	const auto options = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	const auto inner = options->entity();
	const auto install = (cAlphaVersion()
		|| Core::BuildIsCanary
		|| KSandbox::isInside())
		? nullptr
		: inner->add(object_ptr<Button>(
			inner,
			tr::lng_settings_install_beta(),
			st::settingsButtonNoIcon));

	const auto check = inner->add(object_ptr<Button>(
		inner,
		tr::lng_settings_check_now(),
		st::settingsButtonNoIcon));
	const auto update = Ui::CreateChild<Button>(
		check,
		tr::lng_update_telegram(),
		st::settingsUpdate);
	update->hide();
	check->widthValue() | rpl::on_next([=](int width) {
		update->resizeToWidth(width);
		update->moveToLeft(0, 0);
	}, update->lifetime());

	rpl::combine(
		toggle->widthValue(),
		label->widthValue()
	) | rpl::on_next([=] {
		label->moveToLeft(
			st::settingsUpdateStatePosition.x(),
			st::settingsUpdateStatePosition.y());
	}, label->lifetime());
	label->setAttribute(Qt::WA_TransparentForMouseEvents);

	toggle->toggleOn(rpl::single(cAutoUpdate()));
	toggle->toggledValue(
	) | rpl::filter([](bool toggled) {
		return (toggled != cAutoUpdate());
	}) | rpl::on_next([=](bool toggled) {
		cSetAutoUpdate(toggled);

		Local::writeSettings();
		Core::UpdateChecker checker;
		if (cAutoUpdate()) {
			checker.start();
		} else {
			checker.stop();
			SetDefaultStatus(checker, texts, downloading, update, version);
		}
	}, toggle->lifetime());

	if (install) {
		install->toggleOn(rpl::single(cInstallBetaVersion()));
		install->toggledValue(
		) | rpl::filter([](bool toggled) {
			return (toggled != cInstallBetaVersion());
		}) | rpl::on_next([=](bool toggled) {
			cSetInstallBetaVersion(toggled);
			Core::Launcher::Instance().writeInstallBetaVersionsSetting();

			Core::UpdateChecker checker;
			checker.stop();
			if (toggled) {
				cSetLastUpdateCheck(0);
			}
			checker.start();
		}, toggle->lifetime());
	}

	Core::UpdateChecker checker;
	options->toggleOn(rpl::combine(
		toggle->toggledValue(),
		downloading->events_starting_with(
			checker.state() == Core::UpdateChecker::State::Download)
	) | rpl::map([](bool check, bool downloading) {
		return check && !downloading;
	}));

	SubscribeToUpdateChecker(checker, options, texts, downloading, update);
	SetDefaultStatus(checker, texts, downloading, update, version);

	check->addClickHandler([] {
		Core::UpdateChecker checker;

		cSetLastUpdateCheck(0);
		checker.start();
	});
	update->addClickHandler([] {
		if (!Core::UpdaterDisabled()) {
			Core::checkReadyUpdate();
		}
		Core::Restart();
	});
}

void SetupWindowTitleContent(
		Window::SessionController *controller,
		not_null<Ui::VerticalLayout*> container) {
	const auto checkbox = [&](rpl::producer<QString> &&label, bool checked) {
		return object_ptr<Ui::Checkbox>(
			container,
			std::move(label),
			checked,
			st::settingsCheckbox);
	};
	const auto addCheckbox = [&](
			rpl::producer<QString> &&label,
			bool checked) {
		return container->add(
			checkbox(std::move(label), checked),
			st::settingsCheckboxPadding);
	};
	const auto settings = &Core::App().settings();
	if (controller) {
		const auto content = [=] {
			return settings->windowTitleContent();
		};
		const auto showChatName = addCheckbox(
			tr::lng_settings_title_chat_name(),
			!content().hideChatName);
		BindTitleChatNameCheckbox(showChatName);

#ifdef Q_OS_MACOS
		const auto showChatIcon = addCheckbox(
			tr::lng_settings_title_chat_icon(),
			Platform::WindowTitleChatIconShown());
		BindTitleChatIconCheckbox(showChatIcon);
#endif // Q_OS_MACOS

		if (Core::App().domain().accountsAuthedCount() > 1) {
			const auto showAccountName = addCheckbox(
				tr::lng_settings_title_account_name(),
				!content().hideAccountName);
			showAccountName->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return (checked == content().hideAccountName);
			}) | rpl::on_next([=](bool checked) {
				auto updated = content();
				updated.hideAccountName = !checked;
				settings->setWindowTitleContent(updated);
				Core::App().saveSettingsDelayed();
			}, showAccountName->lifetime());
		}

		const auto showTotalUnread = addCheckbox(
			tr::lng_settings_title_total_count(),
			!content().hideTotalUnread);
		showTotalUnread->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked == content().hideTotalUnread);
		}) | rpl::on_next([=](bool checked) {
			auto updated = content();
			updated.hideTotalUnread = !checked;
			settings->setWindowTitleContent(updated);
			Core::App().saveSettingsDelayed();
		}, showTotalUnread->lifetime());
	}

	if (Ui::Platform::NativeWindowFrameSupported()) {
		const auto nativeFrame = addCheckbox(
			Platform::IsWayland()
				? tr::lng_settings_qt_frame()
				: tr::lng_settings_native_frame(),
			Core::App().settings().nativeWindowFrame());

		nativeFrame->checkedChanges(
		) | rpl::filter([](bool checked) {
			return (checked != Core::App().settings().nativeWindowFrame());
		}) | rpl::on_next([=](bool checked) {
			Core::App().settings().setNativeWindowFrame(checked);
			Core::App().saveSettingsDelayed();
		}, nativeFrame->lifetime());
	}
}

void SetupSystemIntegrationContent(
		Window::SessionController *controller,
		not_null<Ui::VerticalLayout*> container) {
	using WorkMode = Core::Settings::WorkMode;

	const auto checkbox = [&](rpl::producer<QString> &&label, bool checked) {
		return object_ptr<Ui::Checkbox>(
			container,
			std::move(label),
			checked,
			st::settingsCheckbox);
	};
	const auto addCheckbox = [&](
			rpl::producer<QString> &&label,
			bool checked) {
		return container->add(
			checkbox(std::move(label), checked),
			st::settingsCheckboxPadding);
	};
	const auto addSlidingCheckbox = [&](
			rpl::producer<QString> &&label,
			bool checked) {
		return container->add(
			object_ptr<Ui::SlideWrap<Ui::Checkbox>>(
				container,
				checkbox(std::move(label), checked),
				st::settingsCheckboxPadding));
	};

	const auto settings = &Core::App().settings();
	if (Platform::TrayIconSupported()) {
		const auto trayEnabled = [=] {
			const auto workMode = settings->workMode();
			return (workMode == WorkMode::TrayOnly)
				|| (workMode == WorkMode::WindowAndTray);
		};
		const auto tray = addCheckbox(
			tr::lng_settings_workmode_tray(),
			trayEnabled());
		const auto monochrome = Platform::HasMonochromeSetting()
			? addSlidingCheckbox(
				tr::lng_settings_monochrome_icon(),
				settings->trayIconMonochrome())
			: nullptr;
		if (monochrome) {
			monochrome->toggle(tray->checked(), anim::type::instant);

			monochrome->entity()->checkedChanges(
			) | rpl::filter([=](bool value) {
				return (value != settings->trayIconMonochrome());
			}) | rpl::on_next([=](bool value) {
				settings->setTrayIconMonochrome(value);
				Core::App().saveSettingsDelayed();
			}, monochrome->lifetime());
		}

		const auto taskbarEnabled = [=] {
			const auto workMode = settings->workMode();
			return (workMode == WorkMode::WindowOnly)
				|| (workMode == WorkMode::WindowAndTray);
		};
		const auto taskbar = Platform::SkipTaskbarSupported()
			? addCheckbox(
				tr::lng_settings_workmode_window(),
				taskbarEnabled())
			: nullptr;

		const auto updateWorkmode = [=] {
			const auto newMode = tray->checked()
				? ((!taskbar || taskbar->checked())
					? WorkMode::WindowAndTray
					: WorkMode::TrayOnly)
				: WorkMode::WindowOnly;
			if ((newMode == WorkMode::WindowAndTray
				|| newMode == WorkMode::TrayOnly)
				&& settings->workMode() != newMode) {
				cSetSeenTrayTooltip(false);
			}
			settings->setWorkMode(newMode);
			Core::App().saveSettingsDelayed();
		};

		tray->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != trayEnabled());
		}) | rpl::on_next([=](bool checked) {
			if (!checked && taskbar && !taskbar->checked()) {
				taskbar->setChecked(true);
			} else {
				updateWorkmode();
			}
			if (monochrome) {
				monochrome->toggle(checked, anim::type::normal);
			}
		}, tray->lifetime());

		if (taskbar) {
			taskbar->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return (checked != taskbarEnabled());
			}) | rpl::on_next([=](bool checked) {
				if (!checked && !tray->checked()) {
					tray->setChecked(true);
				} else {
					updateWorkmode();
				}
			}, taskbar->lifetime());
		}
	}

#ifdef Q_OS_MACOS
	const auto warnBeforeQuit = addCheckbox(
		tr::lng_settings_mac_warn_before_quit(
			lt_text,
			rpl::single(Platform::ConfirmQuit::QuitKeysString())),
		settings->macWarnBeforeQuit());
	warnBeforeQuit->checkedChanges(
	) | rpl::filter([=](bool checked) {
		return (checked != settings->macWarnBeforeQuit());
	}) | rpl::on_next([=](bool checked) {
		settings->setMacWarnBeforeQuit(checked);
		Core::App().saveSettingsDelayed();
	}, warnBeforeQuit->lifetime());

#ifndef OS_MAC_STORE
	const auto enabled = [=] {
		const auto digest = base::Platform::CurrentCustomAppIconDigest();
		return digest && (settings->macRoundIconDigest() == digest);
	};
	const auto roundIcon = addCheckbox(
		tr::lng_settings_mac_round_icon(),
		enabled());
	roundIcon->checkedChanges(
	) | rpl::filter([=](bool checked) {
		return (checked != enabled());
	}) | rpl::on_next([=](bool checked) {
		const auto digest = checked
			? base::Platform::SetCustomAppIcon(IconMacRound())
			: std::optional<uint64>();
		if (!checked) {
			base::Platform::ClearCustomAppIcon();
		}
		Window::OverrideApplicationIcon(checked ? IconMacRound() : QImage());
		Core::App().refreshApplicationIcon();
		settings->setMacRoundIconDigest(digest);
		Core::App().saveSettings();
	}, roundIcon->lifetime());
#endif // OS_MAC_STORE
#elif defined Q_OS_WIN // Q_OS_MACOS
	using Behavior = Core::Settings::CloseBehavior;
	const auto closeToTaskbar = addSlidingCheckbox(
		tr::lng_settings_close_to_taskbar(),
		settings->closeBehavior() == Behavior::CloseToTaskbar);

	const auto closeToTaskbarShown = std::make_shared<
		rpl::variable<bool>
	>(false);
	settings->workModeValue(
	) | rpl::on_next([=](WorkMode workMode) {
		*closeToTaskbarShown = !Core::App().tray().has();
	}, closeToTaskbar->lifetime());

	closeToTaskbar->toggleOn(closeToTaskbarShown->value());
	closeToTaskbar->entity()->checkedChanges(
	) | rpl::map([=](bool checked) {
		return checked ? Behavior::CloseToTaskbar : Behavior::Quit;
	}) | rpl::filter([=](Behavior value) {
		return (settings->closeBehavior() != value);
	}) | rpl::on_next([=](Behavior value) {
		settings->setCloseBehavior(value);
		Local::writeSettings();
	}, closeToTaskbar->lifetime());
#endif // Q_OS_MACOS || Q_OS_WIN

	if (Platform::AutostartSupported() && controller) {
		const auto minimizedToggled = [=] {
			// This path also avoids hiding a verified launch prompt.
			return cStartMinimized()
				&& !controller->session().domain().local().hasLocalPasscode();
		};

		const auto autostart = addCheckbox(
			tr::lng_settings_auto_start(),
			cAutoStart());
		const auto minimized = addSlidingCheckbox(
			tr::lng_settings_start_min(),
			minimizedToggled());

		autostart->checkedChanges(
		) | rpl::filter([](bool checked) {
			return (checked != cAutoStart());
		}) | rpl::on_next([=](bool checked) {
			const auto weak = base::make_weak(controller);
			cSetAutoStart(checked);
			Platform::AutostartToggle(checked, crl::guard(autostart, [=](
					bool enabled) {
				if (checked && !enabled && weak) {
					weak->window().showToast(
						Lang::Hard::AutostartEnableError());
				}
				Ui::PostponeCall(autostart, [=] {
					autostart->setChecked(enabled);
				});
				if (enabled || !minimized->entity()->checked()) {
					Local::writeSettings();
				} else {
					minimized->entity()->setChecked(false);
				}
			}));
		}, autostart->lifetime());

		Platform::AutostartRequestStateFromSystem(crl::guard(
			controller,
			[=](bool enabled) { autostart->setChecked(enabled); }));

		minimized->toggleOn(autostart->checkedValue());
		minimized->entity()->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != minimizedToggled());
		}) | rpl::on_next([=](bool checked) {
			// Keep the verified prompt refusal in this path too.
			if (controller->session().domain().local().hasLocalPasscode()) {
				minimized->entity()->setChecked(false);
				controller->show(Ui::MakeInformBox(
					tr::lng_error_start_minimized_passcoded()));
			} else {
				cSetStartMinimized(checked);
				Local::writeSettings();
			}
		}, minimized->lifetime());

		controller->session().domain().local().localPasscodeChanged(
		) | rpl::on_next([=] {
			minimized->entity()->setChecked(minimizedToggled());
		}, minimized->lifetime());
	}

	if (Platform::IsWindows() && !Platform::IsWindowsStoreBuild()) {
		const auto sendto = addCheckbox(
			tr::lng_settings_add_sendto(),
			cSendToMenu());

		sendto->checkedChanges(
		) | rpl::filter([](bool checked) {
			return (checked != cSendToMenu());
		}) | rpl::on_next([](bool checked) {
			cSetSendToMenu(checked);
			psSendToMenu(checked);
			Local::writeSettings();
		}, sendto->lifetime());
	}
}

void SetupAnimations(
		not_null<Window::Controller*> window,
		not_null<Ui::VerticalLayout*> container) {
	container->add(object_ptr<Button>(
		container,
		tr::lng_settings_power_menu(),
		st::settingsButtonNoIcon
	))->setClickedCallback([=] {
		window->show(Box(PowerSavingBox, PowerSaving::Flags()));
	});
}

void ArchiveSettingsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(tr::lng_settings_archive_title());
	box->setWidth(st::boxWideWidth);

	box->addButton(tr::lng_about_done(), [=] { box->closeBox(); });

	PreloadArchiveSettings(&controller->session());

	struct State {
		Ui::SlideWrap<Ui::VerticalLayout> *foldersWrap = nullptr;
		Ui::SettingsButton *folders = nullptr;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto privacy = &controller->session().api().globalPrivacy();

	const auto container = box->verticalLayout();
	AddSkip(container);
	AddSubsectionTitle(container, tr::lng_settings_unmuted_chats());

	using Unarchive = Api::UnarchiveOnNewMessage;
	container->add(object_ptr<Button>(
		container,
		tr::lng_settings_always_in_archive(),
		st::settingsButtonNoIcon
	))->toggleOn(privacy->unarchiveOnNewMessage(
	) | rpl::map(
		rpl::mappers::_1 == Unarchive::None
	))->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		const auto current = privacy->unarchiveOnNewMessageCurrent();
		state->foldersWrap->toggle(!toggled, anim::type::normal);
		return toggled != (current == Unarchive::None);
	}) | rpl::on_next([=](bool toggled) {
		privacy->updateUnarchiveOnNewMessage(toggled
			? Unarchive::None
			: state->folders->toggled()
			? Unarchive::NotInFoldersUnmuted
			: Unarchive::AnyUnmuted);
	}, container->lifetime());

	AddSkip(container);
	AddDividerText(container, tr::lng_settings_unmuted_chats_about());

	state->foldersWrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	const auto inner = state->foldersWrap->entity();
	AddSkip(inner);
	AddSubsectionTitle(inner, tr::lng_settings_chats_from_folders());

	state->folders = inner->add(object_ptr<Button>(
		inner,
		tr::lng_settings_always_in_archive(),
		st::settingsButtonNoIcon
	))->toggleOn(privacy->unarchiveOnNewMessage(
	) | rpl::map(
		rpl::mappers::_1 != Unarchive::AnyUnmuted
	));
	state->folders->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		const auto current = privacy->unarchiveOnNewMessageCurrent();
		return toggled != (current != Unarchive::AnyUnmuted);
	}) | rpl::on_next([=](bool toggled) {
		const auto current = privacy->unarchiveOnNewMessageCurrent();
		privacy->updateUnarchiveOnNewMessage(!toggled
			? Unarchive::AnyUnmuted
			: (current == Unarchive::AnyUnmuted)
			? Unarchive::NotInFoldersUnmuted
			: current);
	}, inner->lifetime());

	AddSkip(inner);
	AddDividerText(inner, tr::lng_settings_chats_from_folders_about());

	state->foldersWrap->toggle(
		privacy->unarchiveOnNewMessageCurrent() != Unarchive::None,
		anim::type::instant);

	SetupArchiveAndMute(controller, box->verticalLayout());
}

void PreloadArchiveSettings(not_null<::Main::Session*> session) {
	session->api().globalPrivacy().reload();
}

Type AdvancedId() {
	return Advanced::Id();
}

} // namespace Settings
