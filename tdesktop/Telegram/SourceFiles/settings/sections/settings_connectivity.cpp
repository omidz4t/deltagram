/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "settings/sections/settings_connectivity.h"

#include "delta/account_backend.h"
#include "delta/delta_bridge.h"

#include "lang/lang_keys.h"
#include "settings/sections/settings_main.h"
#include "settings/sections/settings_relays.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>
#include <QtCore/QVector>
#include <QtGui/QPainter>
#include <QtGui/QTextDocumentFragment>

#include <algorithm>

namespace Settings {
namespace {

using namespace Builder;

struct QuotaInfo {
	QString label;
	int percent = 0;
	QString color;
};

struct RelayStatusInfo {
	QString host;
	QString status;
	QString dotColor;
	QVector<QuotaInfo> quotas;
};

struct ParsedSection {
	QString title;
	QVector<RelayStatusInfo> relays;
	QStringList notes;
	QString noteDotColor;
};

[[nodiscard]] QString UnescapeHtml(const QString &html) {
	return QTextDocumentFragment::fromHtml(html).toPlainText().simplified();
}

[[nodiscard]] QColor StatusDotColor(const QString &name) {
	if (name == u"green"_q) {
		return QColor(0x34, 0xc7, 0x59);
	} else if (name == u"yellow"_q) {
		return QColor(0xfd, 0xc6, 0x25);
	} else if (name == u"red"_q) {
		return QColor(0xf3, 0x3b, 0x2d);
	}
	return QColor(0x80, 0x80, 0x80);
}

[[nodiscard]] QVector<ParsedSection> ParseConnectivityHtml(const QString &html) {
	QVector<ParsedSection> result;
	if (html.isEmpty()) {
		return result;
	}

	static const auto kSectionRe = QRegularExpression(
		u"<h3>(.*?)</h3>(.*?)(?=<h3>|</body>|$)"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);
	static const auto kTransportRe = QRegularExpression(
		u"<li\\s+class=\"transport\">(.*?)</li>\\s*(?=<li\\s+class=\"transport\">|</ul>|$)"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);
	static const auto kDotRe = QRegularExpression(
		u"class=\"dot\\s+(green|yellow|red|grey)\""_q,
		QRegularExpression::CaseInsensitiveOption);
	static const auto kHostStatusRe = QRegularExpression(
		u"<b>(.*?)</b>\\s*([^<]*)"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);
	static const auto kQuotaListRe = QRegularExpression(
		u"<ul\\s+class=\"quota-list\">(.*?)</ul>"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);
	static const auto kQuotaItemRe = QRegularExpression(
		u"<li>(.*?)<div\\s+class=\"bar\"><div\\s+class=\"progress\\s+(green|yellow|red|grey)\"[^>]*>(\\d+)%</div></div></li>"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);
	static const auto kLiRe = QRegularExpression(
		u"<li[^>]*>(.*?)</li>"_q,
		QRegularExpression::DotMatchesEverythingOption
			| QRegularExpression::CaseInsensitiveOption);

	auto it = kSectionRe.globalMatch(html);
	while (it.hasNext()) {
		const auto match = it.next();
		ParsedSection section;
		section.title = UnescapeHtml(match.captured(1));
		const auto body = match.captured(2);

		auto tIt = kTransportRe.globalMatch(body);
		while (tIt.hasNext()) {
			const auto tBody = tIt.next().captured(1);
			RelayStatusInfo relay;
			if (const auto dotMatch = kDotRe.match(tBody); dotMatch.hasMatch()) {
				relay.dotColor = dotMatch.captured(1).toLower();
			}
			if (const auto hsMatch = kHostStatusRe.match(tBody); hsMatch.hasMatch()) {
				relay.host = UnescapeHtml(hsMatch.captured(1));
				if (relay.host.endsWith(':')) {
					relay.host.chop(1);
				}
				relay.status = UnescapeHtml(hsMatch.captured(2));
			}
			if (const auto qListMatch = kQuotaListRe.match(tBody); qListMatch.hasMatch()) {
				auto qIt = kQuotaItemRe.globalMatch(qListMatch.captured(1));
				while (qIt.hasNext()) {
					const auto qMatch = qIt.next();
					QuotaInfo q;
					q.label = UnescapeHtml(qMatch.captured(1));
					q.color = qMatch.captured(2).toLower();
					q.percent = std::clamp(qMatch.captured(3).toInt(), 0, 100);
					relay.quotas.push_back(std::move(q));
				}
			}
			if (!relay.host.isEmpty() || !relay.status.isEmpty()) {
				section.relays.push_back(std::move(relay));
			}
		}

		if (section.relays.isEmpty()) {
			if (const auto dotMatch = kDotRe.match(body); dotMatch.hasMatch()) {
				section.noteDotColor = dotMatch.captured(1).toLower();
			}
			auto liIt = kLiRe.globalMatch(body);
			while (liIt.hasNext()) {
				const auto text = UnescapeHtml(liIt.next().captured(1));
				if (!text.isEmpty()) {
					section.notes.push_back(text);
				}
			}
			if (section.notes.isEmpty()) {
				const auto plain = UnescapeHtml(body);
				if (!plain.isEmpty()) {
					section.notes.push_back(plain);
				}
			}
		}

		if (!section.title.isEmpty()
			|| !section.relays.isEmpty()
			|| !section.notes.isEmpty()) {
			result.push_back(std::move(section));
		}
	}

	return result;
}

class RelayStatusCard final : public Ui::RpWidget {
public:
	RelayStatusCard(QWidget *parent, RelayStatusInfo info)
	: RpWidget(parent)
	, _info(std::move(info)) {
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto padY = 12;
		const auto headerH = 22;
		const auto quotaRowH = 34;
		const auto quotaGap = _info.quotas.isEmpty() ? 0 : 8;
		return padY * 2 + headerH + quotaGap + int(_info.quotas.size()) * quotaRowH;
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = rect();

		// Rounded card surface
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(r, 10, 10);

		const auto padX = 14;
		const auto padY = 12;
		const auto headerTop = padY;
		const auto headerH = 22;

		// Status dot
		const auto dotSize = 9;
		const auto dotColor = StatusDotColor(_info.dotColor);
		p.setBrush(dotColor);
		p.drawEllipse(
			padX,
			headerTop + (headerH - dotSize) / 2,
			dotSize,
			dotSize);

		// Status text on right
		p.setFont(st::normalFont);
		const auto statusW = _info.status.isEmpty()
			? 0
			: st::normalFont->width(_info.status);
		if (!_info.status.isEmpty()) {
			p.setPen(_info.dotColor == u"green"_q
				? QPen(QColor(0x34, 0xc7, 0x59))
				: (_info.dotColor == u"red"_q
					? QPen(QColor(0xf3, 0x3b, 0x2d))
					: (_info.dotColor == u"yellow"_q
						? QPen(QColor(0xfd, 0xc6, 0x25))
						: QPen(st::windowSubTextFg->c))));
			p.drawText(
				QRect(r.width() - padX - statusW, headerTop, statusW, headerH),
				Qt::AlignRight | Qt::AlignVCenter,
				_info.status);
		}

		// Host name on left
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg);
		const auto hostLeft = padX + dotSize + 10;
		const auto hostAvail = std::max(
			0,
			r.width() - hostLeft - padX - (statusW > 0 ? statusW + 10 : 0));
		const auto hostElided = st::semiboldFont->elided(_info.host, hostAvail);
		p.drawText(
			QRect(hostLeft, headerTop, hostAvail, headerH),
			Qt::AlignLeft | Qt::AlignVCenter,
			hostElided);

		// Quotas
		auto y = headerTop + headerH + 8;
		for (const auto &q : _info.quotas) {
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg);
			const auto pctText = u"%1%"_q.arg(q.percent);
			const auto pctW = st::normalFont->width(pctText);
			const auto labelAvail = std::max(0, r.width() - padX * 2 - pctW - 8);
			p.drawText(
				QRect(padX, y, labelAvail, 18),
				Qt::AlignLeft | Qt::AlignVCenter,
				st::normalFont->elided(q.label, labelAvail));
			p.drawText(
				QRect(r.width() - padX - pctW, y, pctW, 18),
				Qt::AlignRight | Qt::AlignVCenter,
				pctText);

			// Sleek 6px rounded progress track + fill
			const auto barY = y + 22;
			const auto barH = 6;
			const auto barW = std::max(0, r.width() - padX * 2);
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgRipple);
			p.drawRoundedRect(QRect(padX, barY, barW, barH), 3, 3);

			if (q.percent > 0 && barW > 0) {
				const auto fillW = std::max(barH, (barW * q.percent) / 100);
				const auto fillColor = (q.color == u"red"_q)
					? QColor(0xf3, 0x3b, 0x2d)
					: (q.color == u"yellow"_q)
					? QColor(0xfd, 0xc6, 0x25)
					: st::windowBgActive->c;
				p.setBrush(fillColor);
				p.drawRoundedRect(QRect(padX, barY, std::min(fillW, barW), barH), 3, 3);
			}
			y += 34;
		}
	}

private:
	RelayStatusInfo _info;

};

class NoteStatusCard final : public Ui::RpWidget {
public:
	NoteStatusCard(QWidget *parent, QString text, QString dotColor)
	: RpWidget(parent)
	, _text(std::move(text))
	, _dotColor(std::move(dotColor))
	, _label(this, _text, st::boxLabel) {
		_label.setSelectable(true);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto padX = 14;
		const auto padY = 12;
		const auto dotOffset = _dotColor.isEmpty() ? 0 : 19;
		const auto avail = std::max(1, newWidth - padX * 2 - dotOffset);
		_label.resizeToWidth(avail);
		_label.moveToLeft(padX + dotOffset, padY, newWidth);
		return padY * 2 + std::max(20, _label.height());
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(rect(), 10, 10);
		if (!_dotColor.isEmpty()) {
			const auto dotSize = 9;
			p.setBrush(StatusDotColor(_dotColor));
			p.drawEllipse(14, 12 + (20 - dotSize) / 2, dotSize, dotSize);
		}
	}

private:
	QString _text;
	QString _dotColor;
	Ui::FlatLabel _label;

};

class Connectivity final : public Section<Connectivity> {
public:
	Connectivity(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

Connectivity::Connectivity(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> Connectivity::title() {
	return rpl::single(u"Connectivity"_q);
}

void Connectivity::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto controller = this->controller();
	const auto session = &controller->session();

	const auto side = st::defaultSubsectionTitlePadding.left();
	const auto skip = st::defaultVerticalListSkip;

	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));

	if (!Delta::UsesCoreBackend(session) || !Delta::OwnsSession(session)) {
		Ui::AddSkip(body);
		Ui::AddDividerText(
			body,
			rpl::single(u"Connectivity is not available."_q));
		Ui::ResizeFitChild(this, content);
		return;
	}

	Ui::AddDivider(content);
	Ui::AddSkip(content);
	const auto relaysBtn = content->add(
		object_ptr<Ui::SettingsButton>(
			content,
			rpl::single(u"Relays"_q),
			st::settingsButton));
	AddButtonIcon(relaysBtn, st::settingsButton, { &st::menuIconNetwork });
	relaysBtn->setClickedCallback([=] {
		showOtherMethod()(RelaysId());
	});
	Ui::AddSkip(content);

	const auto window = base::make_weak(controller);
	const auto weakSession = base::make_weak(session);
	const auto weakContent = base::make_weak(content);
	const auto weakBody = base::make_weak(body);
	const auto generation = Delta::AccountGeneration();
	const auto current = Delta::CaptureAccountGuard();

	const auto renderHtml = [=](const QString &html) {
		if (!weakBody || !weakContent) {
			return;
		}
		while (body->count() > 0) {
			delete body->widgetAt(0);
		}
		const auto sections = ParseConnectivityHtml(html);
		if (sections.isEmpty()) {
			Ui::AddSkip(body);
			const auto fallback = UnescapeHtml(html);
			const auto label = body->add(
				object_ptr<Ui::FlatLabel>(
					body,
					fallback.isEmpty()
						? u"Checking connectivity…"_q
						: fallback,
					st::boxLabel),
				style::margins(side, skip, side, skip * 2));
			label->setSelectable(true);
		} else {
			for (auto i = 0; i < sections.size(); ++i) {
				const auto &sec = sections[i];
				if (i > 0) {
					Ui::AddSkip(body);
					Ui::AddDivider(body);
				}
				Ui::AddSkip(body);
				if (!sec.title.isEmpty()) {
					Ui::AddSubsectionTitle(body, rpl::single(sec.title));
				}
				for (const auto &relay : sec.relays) {
					body->add(
						object_ptr<RelayStatusCard>(body, relay),
						style::margins(side, skip / 2, side, skip));
				}
				for (const auto &note : sec.notes) {
					body->add(
						object_ptr<NoteStatusCard>(
							body,
							note,
							sec.noteDotColor),
						style::margins(side, skip / 2, side, skip));
				}
			}
			Ui::AddSkip(body);
		}
		body->resizeToWidth(body->width());
		content->resizeToWidth(content->width());
	};

	renderHtml(QString());

	const auto reload = [=] {
		if (!window
			|| !weakSession
			|| !weakContent
			|| (current && !current())
			|| generation != Delta::AccountGeneration()
			|| !Delta::OwnsSession(weakSession.get())) {
			return;
		}
		Delta::FetchConnectivityHtml(
			weakSession.get(),
			crl::guard(body, [=](QString html) {
				if (!window
					|| !weakSession
					|| !weakContent
					|| (current && !current())
					|| generation != Delta::AccountGeneration()
					|| !Delta::OwnsSession(weakSession.get())) {
					return;
				}
				renderHtml(html.isEmpty()
					? u"<h3>Connectivity</h3><ul><li>Connectivity is not available.</li></ul>"_q
					: html);
			}));
	};

	reload();

	Delta::Connectivity(
		session
	) | rpl::skip(1) | rpl::on_next([=](int) {
		reload();
	}, content->lifetime());

	style::PaletteChanged(
	) | rpl::on_next(reload, content->lifetime());

	Ui::ResizeFitChild(this, content);
}

const auto kMeta = BuildHelper({
	.id = Connectivity::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_connection_type,
	.icon = &st::menuIconReorder,
	.available = [](not_null<::Main::Session*> session) {
		return Delta::UsesCoreBackend(session);
	},
}, [](SectionBuilder &builder) {
	builder.add(nullptr, [] {
		return SearchEntry{
			.id = u"connectivity/status"_q,
			.title = u"Connectivity"_q,
			.keywords = { u"connectivity"_q, u"imap"_q, u"smtp"_q, u"network"_q, u"status"_q },
		};
	});
});

} // namespace

Type ConnectivityId() {
	return Connectivity::Id();
}

} // namespace Settings
