/*
This file is part of FAgram Desktop,
the unofficial desktop client based on Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL
*/
#include "ayu/ui/fagram/fagram_cards.h"

#include "ayu/fresh_card_segment.h"
#include "ayu/ui/fagram/fagram_design.h"
#include "boxes/peer_list_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/wrap/vertical_layout.h"
#include "base/flat_set.h"
#include "styles/palette.h"
#include "styles/style_ayu_styles.h"

#include <QtGui/QPainterPath>

namespace FA::Ui {
namespace {

using Segment = AyuUiSettings::CardSegment;

constexpr auto kRowProperty = "fa_card_row";
constexpr auto kBlockProperty = "fa_card_block";
constexpr auto kSkipProperty = "fa_card_skip";

struct Item {
	QWidget *row = nullptr;
	int top = 0;
	int bottom = 0;
	bool isRow = false;
};

// A button that lies over a row without being a row of the layout, like the
// toggle half of a split toggle.
struct Overlay {
	::Ui::RippleButton *button = nullptr;
	int center = 0;
};

[[nodiscard]] bool IsRowButton(const QWidget *widget) {
	if (widget->property(kSkipProperty).toBool()) {
		return false;
	} else if (dynamic_cast<const ::Ui::SettingsButton*>(widget)
		|| dynamic_cast<const ::Ui::Checkbox*>(widget)) {
		return true;
	}
	// Other list rows, the folders or the sessions, span the whole width.
	const auto button = dynamic_cast<const ::Ui::RippleButton*>(widget);
	const auto parent = widget->parentWidget();
	return button
		&& !dynamic_cast<const ::Ui::RoundButton*>(widget)
		&& !dynamic_cast<const ::Ui::FlatButton*>(widget)
		&& parent
		&& (widget->width() * 10 >= parent->width() * 9);
}

[[nodiscard]] bool IsRowType(const QWidget *widget) {
	return IsRowButton(widget)
		|| dynamic_cast<const PeerListContent*>(widget)
		|| widget->property(kRowProperty).toBool()
		|| widget->property(kBlockProperty).toBool();
}

void ApplyCard(
		not_null<QWidget*> root,
		not_null<QWidget*> widget,
		const QRectF &card,
		Segment position) {
	const auto local = card.translated(-widget->mapTo(root, QPoint()));
	if (const auto list = dynamic_cast<PeerListContent*>(widget.get())) {
		list->setCard(local, position);
		return;
	}
	const auto button = IsRowButton(widget)
		? dynamic_cast<::Ui::RippleButton*>(widget.get())
		: nullptr;
	if (button) {
		button->setCardSegment(position, local);
	}
	for (const auto child : widget->children()) {
		const auto inner = qobject_cast<QWidget*>(child);
		if (!inner || inner->isHidden()) {
			continue;
		} else if (!button) {
			ApplyCard(root, inner, card, position);
		} else if (const auto half = dynamic_cast<::Ui::SettingsButton*>(
				inner)) {
			half->setCardSegment(
				position,
				card.translated(-half->mapTo(root, QPoint())),
				(half->width() >= button->width()));
		}
	}
}

// Follows the wrappers (slide, fade, padding) that hold a single widget.
[[nodiscard]] QWidget *Unwrap(QWidget *widget) {
	while (!IsRowType(widget)
		&& !dynamic_cast<::Ui::VerticalLayout*>(widget)) {
		auto only = (QWidget*)nullptr;
		for (const auto child : widget->children()) {
			const auto inner = qobject_cast<QWidget*>(child);
			if (!inner || inner->isHidden()) {
				continue;
			} else if (only) {
				return widget;
			}
			only = inner;
		}
		if (!only) {
			return widget;
		}
		widget = only;
	}
	return widget;
}

void Collect(
		not_null<QWidget*> root,
		not_null<::Ui::VerticalLayout*> layout,
		std::vector<Item> &items,
		std::vector<Overlay> &overlays) {
	const auto start = items.size();
	auto rows = base::flat_set<QWidget*>();
	for (auto i = 0, count = layout->count(); i != count; ++i) {
		const auto widget = layout->widgetAt(i).get();
		rows.emplace(widget);
		// WHY: checkboxes are larger than their place in the layout.
		const auto extend = widget->getMargins();
		const auto height = widget->height() - extend.top() - extend.bottom();
		if (widget->isHidden() || height <= 0) {
			continue;
		}
		const auto y = widget->mapTo(root, QPoint(0, extend.top())).y();
		const auto inner = Unwrap(widget);
		if (IsRowType(inner)) {
			const auto margin = layout->rowMargin(i);
			items.push_back({
				.row = inner,
				.top = y - margin.top(),
				.bottom = y + height + margin.bottom(),
				.isRow = true,
			});
		} else if (const auto nested = dynamic_cast<::Ui::VerticalLayout*>(
				inner)) {
			const auto from = items.size();
			Collect(root, nested, items, overlays);
			const auto clipBottom = y + height;
			for (auto k = from; k < items.size();) {
				auto &item = items[k];
				item.top = std::max(item.top, y);
				item.bottom = std::min(item.bottom, clipBottom);
				if (item.bottom <= item.top) {
					items.erase(begin(items) + k);
				} else {
					++k;
				}
			}
		} else {
			items.push_back({
				.top = y,
				.bottom = y + height,
			});
		}
	}
	for (const auto child : layout->children()) {
		const auto button = dynamic_cast<::Ui::SettingsButton*>(child);
		if (button && !button->isHidden() && !rows.contains(button)) {
			const auto y = button->mapTo(root, QPoint(0, 0)).y();
			const auto bottom = y + button->height();
			if (button->width() < layout->width() - 2 * layout->rowInset()) {
				overlays.push_back({ button, y + button->height() / 2 });
				continue;
			}
			// WHY: labels of the premium features lie over a common button.
			const auto from = ranges::find_if(
				begin(items) + start,
				end(items),
				[&](const Item &item) { return item.bottom > y; });
			const auto till = ranges::find_if(
				from,
				end(items),
				[&](const Item &item) { return item.top >= bottom; });
			items.insert(items.erase(from, till), Item{
				.row = button,
				.top = y,
				.bottom = bottom,
				.isRow = true,
			});
		}
	}
}

class Backdrop final : public ::Ui::RpWidget {
public:
	Backdrop(
		QWidget *parent,
		not_null<::Ui::VerticalLayout*> container,
		int inset)
	: RpWidget(parent)
	, _container(container)
	, _inset(inset) {
		setAttribute(Qt::WA_TransparentForMouseEvents);
		container->sizeValue(
		) | rpl::on_next([=](QSize size) {
			setGeometry(0, 0, size.width(), size.height());
			update();
		}, lifetime());
		container->events(
		) | rpl::filter([](not_null<QEvent*> e) {
			const auto type = e->type();
			return (type == QEvent::ChildAdded)
				|| (type == QEvent::ChildRemoved)
				|| (type == QEvent::LayoutRequest);
		}) | rpl::on_next([=] {
			update();
		}, lifetime());
		lower();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto items = std::vector<Item>();
		auto overlays = std::vector<Overlay>();
		Collect(_container, _container, items, overlays);

		auto p = QPainter(this);
		PainterHighQualityEnabler hq(p);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);

		const auto left = double(_inset);
		const auto width = double(this->width() - 2 * _inset);
		const auto halfGap = double(AyuUiSettings::CardSegmentHalfGap());
		const auto count = int(items.size());
		for (auto from = 0; from != count;) {
			if (!items[from].isRow) {
				++from;
				continue;
			}
			auto till = from + 1;
			while (till != count && items[till].isRow) {
				++till;
			}
			for (auto i = from; i != till; ++i) {
				const auto first = (i == from);
				const auto last = (i == till - 1);
				const auto position = (first && last)
					? Segment::Single
					: first
					? Segment::Top
					: last
					? Segment::Bottom
					: Segment::Middle;
				const auto top = first
					? items[i].top
					: ((items[i - 1].bottom + items[i].top) / 2);
				const auto bottom = last
					? items[i].bottom
					: ((items[i].bottom + items[i + 1].top) / 2);
				const auto rect = QRectF(
					left,
					top + (first ? 0. : halfGap),
					width,
					bottom - top - (first ? 0. : halfGap) - (last ? 0. : halfGap));
				p.drawPath(AyuUiSettings::CardSegmentPath(rect, position));
				ApplyCard(_container, items[i].row, rect, position);
				for (const auto &overlay : overlays) {
					if (items[i].top <= overlay.center
						&& items[i].bottom > overlay.center) {
						ApplyCard(_container, overlay.button, rect, position);
					}
				}
			}
			from = till;
		}
		for (const auto &overlay : overlays) {
			const auto inside = ranges::any_of(items, [&](const Item &item) {
				return item.isRow
					&& (item.top <= overlay.center)
					&& (item.bottom > overlay.center);
			});
			if (!inside) {
				overlay.button->setCardSegment(Segment::None);
			}
		}
	}

private:
	const not_null<::Ui::VerticalLayout*> _container;
	const int _inset;

};

} // namespace

void AttachCards(not_null<::Ui::VerticalLayout*> container) {
	AttachCards(container, st::fagramCardInset);
}

void AttachCards(not_null<::Ui::VerticalLayout*> container, int inset) {
	if (InCards(container)) {
		return;
	}
	container->setProperty("fa_cards", true);
	container->setRowInset(inset);
	::Ui::CreateChild<Backdrop>(container.get(), container, inset);
}

void MarkAsRow(not_null<QWidget*> widget) {
	widget->setProperty(kRowProperty, true);
}

void SkipCard(not_null<QWidget*> widget) {
	widget->setProperty(kSkipProperty, true);
}

void PaintCardCorners(QPainter &p, const QRect &rect) {
	auto corners = QPainterPath();
	corners.addRect(rect);
	corners = corners.subtracted(AyuUiSettings::CardSegmentPath(
		rect,
		Segment::Single));
	auto hq = PainterHighQualityEnabler(p);
	p.fillPath(corners, st::windowBg);
}

void MarkAsBlock(not_null<QWidget*> widget) {
	widget->setProperty(kBlockProperty, true);
}

::Ui::VerticalBlocks CreateProfileBlocks(
		not_null<::Ui::VerticalLayout*> layout,
		::Ui::VerticalBlocks::Args args) {
	if (Enabled()) {
		// The first card stands as far from the actions as cards from each other.
		::Ui::AddSkip(layout, st::fagramProfileTopSkip);
		// The profile column is narrow, its cards keep closer to the edges.
		AttachCards(layout, st::fagramProfileCardInset);
		args.cards = ::Ui::VerticalBlocks::Cards{
			.gap = st::fagramDividerGap,
			.textPadding = st::fagramDescriptionPadding,
			.preparePart = [](not_null<::Ui::RpWidget*> part) {
				MarkAsBlock(part);
			},
		};
	}
	return ::Ui::VerticalBlocks(layout, std::move(args));
}

bool InCards(not_null<QWidget*> widget) {
	return AyuUiSettings::InCards(widget);
}

} // namespace FA::Ui
