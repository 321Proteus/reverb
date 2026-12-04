#pragma once

/**
 * @file components.hpp
 * @brief The controller's building blocks: a switch, a knob, a piano and a
 * sample pad
 */
#include <QtWidgets>
QT_USE_NAMESPACE

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace rv::qt {

// A key's name, C4 = 60 ("C#3")
inline QString key_name(int key) {
	static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F",
		"F#", "G", "G#", "A", "A#", "B" };
	return QString("%1%2").arg(kNames[key % 12]).arg(key / 12 - 1);
}

/**
 * @brief A switch between a few choices in the classic IDA style: adjacent
 * checkable tool buttons, one always down
 */
class Switch : public QWidget {
public:
	std::function<void(int index)> on_changed;

	Switch(const QStringList& labels, QWidget* parent) : QWidget(parent) {
		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* group = new QButtonGroup(this);
		group->setExclusive(true);

		for (int i = 0; i < labels.size(); i++) {
			auto* b = new QToolButton(this);
			b->setText(labels[i]);
			b->setCheckable(true);
			b->setToolButtonStyle(Qt::ToolButtonTextOnly);
			group->addButton(b, i);
			layout->addWidget(b);
			buttons_.push_back(b);
		}

		if (!buttons_.empty()) buttons_[0]->setChecked(true);

		QObject::connect(group, &QButtonGroup::idClicked, this, [this](int id) {
			if (id == index_) return;
			index_ = id;
			if (on_changed) on_changed(id);
		});
	}

	int index() const { return index_; }

	/// Sets it without calling on_changed
	void set_index(int i) {
		if (i < 0 || i >= int(buttons_.size())) return;
		index_ = i;
		buttons_[size_t(i)]->setChecked(true);
	}

	void setToolTip(const QString& tip) {
		for (QToolButton* b : buttons_)
			b->setToolTip(tip);
	}

private:
	std::vector<QToolButton*> buttons_;
	int index_ = 0;
};

/**
 * @brief A value knob: Qt's dial, with the label written over it and value
 * under it. Updated by drag, scroll or arrows.
 */
class Knob : public QWidget {
public:
	std::function<void(double value)> on_changed;

	explicit Knob(QWidget* parent) : QWidget(parent) {

		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(1);

		name_ = new QLabel(this);
		name_->setAlignment(Qt::AlignHCenter);
		dial_ = new Dial(this);
		dial_->setFixedSize(34, 34);
		dial_->setNotchesVisible(true);
		dial_->setWrapping(false);
		value_ = new QLabel(this);
		value_->setAlignment(Qt::AlignHCenter);

		// As wide as the widest value, so that nothing moves as it changes
		value_->setMinimumWidth(
			QFontMetrics(value_->font()).horizontalAdvance("-120.0 dBFS"));

		layout->addWidget(name_);
		layout->addWidget(dial_, 0, Qt::AlignHCenter);
		layout->addWidget(value_);

		dial_->reset = [this] { dial_->setValue(index(default_)); };
		QObject::connect(dial_, &QDial::valueChanged, this, [this](int i) {
			const double v = lo_ + i * step_;
			value_->setText(format_(v));
			if (on_changed) on_changed(v);
		});
	}

	void configure(const QString& name, double lo, double hi, double step,
		double def, std::function<QString(double)> format) {
		lo_ = lo;
		step_ = step;
		default_ = def;
		format_ = std::move(format);
		name_->setText(name);
		const QSignalBlocker block(dial_);
		dial_->setRange(0, index(hi));
		dial_->setPageStep(std::max(1, dial_->maximum() / 10));
		dial_->setNotchTarget(std::max(1.0, dial_->maximum() / 20.0));
	}

	void set_value(double v) {
		const QSignalBlocker block(dial_);
		dial_->setValue(index(v));
		value_->setText(format_(lo_ + dial_->value() * step_));
	}

	void setToolTip(const QString& tip) {
		name_->setToolTip(tip);
		dial_->setToolTip(tip);
		value_->setToolTip(tip);
	}

private:
	struct Dial : public QDial {
		std::function<void()> reset;
		using QDial::QDial;
		void mouseDoubleClickEvent(QMouseEvent*) override {
			if (reset) reset();
		}
	};

	QLabel *name_, *value_;
	Dial* dial_;
	double lo_ = 0.0, step_ = 1.0, default_ = 0.0;
	std::function<QString(double)> format_ = [](double v) {
		return QString::number(v);
	};

	int index(double v) const { return int(std::lround((v - lo_) / step_)); }
};

/**
 * @brief A minimalist piano roll keyboard. It shows two octaves and the
 * top C, and more keys as it grows to at most 88. A key plays while it's held,
 * and a drag plays the keys it crosses.
 */
class Piano : public QWidget {
public:
	static constexpr int WHITES_88 = 52;	 ///< A0 to C8
	static constexpr int MIN_WHITES = 15;	 ///< Two octaves and the top C
	static constexpr int MIN_KEY_WIDTH = 18; ///< px: more width shows more keys
	static constexpr int C3 = 2 + 7 * 2;	 ///< White index of C3, from A0

	// The key of white key @p w (0 is A0, MIDI 21)
	static int white_key(int w) {
		static const int kSemis[7] = { 0, 2, 3, 5, 7, 8, 10 }; // A B C D E F G
		return 21 + 12 * (w / 7) + kSemis[w % 7];
	}

	// Whether a black key follows white key @p w (not after B or E)
	static bool black_after(int w) {
		const int n = w % 7;
		return n != 1 && n != 4 && w < WHITES_88 - 1;
	}

	std::function<void(int key)> on_press;
	std::function<void()> on_release;
	std::function<void()> on_range; ///< The keys shown changed

	explicit Piano(QWidget* parent) : QWidget(parent) {
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}
	~Piano() override { release(); }

	int count() const {
		return std::clamp(width() / MIN_KEY_WIDTH, MIN_WHITES, WHITES_88);
	}
	// The lowest white key shown, from A0: the one wanted, if it fits
	int first() const { return std::clamp(first_, 0, WHITES_88 - count()); }

	// The lowest white key wanted, from A0, kept while the piano is resized
	int wanted_first() const { return first_; }
	void set_first(int white) {
		first_ = std::clamp(white, 0, WHITES_88 - 1);
		update();
		if (on_range) on_range();
	}

	// The lowest and highest keys shown
	std::pair<int, int> range() const {
		return { white_key(first()), white_key(first() + count() - 1) };
	}

	// Moves the keys shown by @p whites white keys
	void shift(int whites) {
		set_first(std::clamp(first() + whites, 0, WHITES_88 - count()));
	}

	QSize sizeHint() const override { return { MIN_WHITES * 30, 120 }; }
	QSize minimumSizeHint() const override { return { MIN_WHITES * 12, 60 }; }

protected:
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		const int n = count(), f = first();
		const double wk = double(width() - 1) / n, h = height() - 1;
		const QColor lit = palette().color(QPalette::Highlight);

		QFont font = p.font();
		font.setPointSizeF(std::clamp(wk * 0.35, 6.0, 9.0));
		p.setFont(font);

		for (int i = 0; i < n; i++) {
			const int key = white_key(f + i);
			const QRectF r(i * wk, 0, wk, h);

			p.setPen(QColor(60, 60, 60));
			p.setBrush(key == held_ ? lit : QColor(250, 250, 250));
			p.drawRect(r);

			if (key % 12 == 0) { // name the Cs
				p.setPen(QColor(90, 90, 90));
				p.drawText(r.adjusted(0, 0, 0, -4),
					Qt::AlignHCenter | Qt::AlignBottom, key_name(key));
			}
		}

		for (int i = 0; i < n - 1; i++) {
			if (!black_after(f + i)) continue;

			const int key = white_key(f + i) + 1;
			p.setPen(QColor(20, 20, 20));
			p.setBrush(key == held_ ? lit.darker(130) : QColor(30, 30, 30));
			p.drawRect(black_rect(i, wk, h));
		}
	}

	void mousePressEvent(QMouseEvent* e) override {
		if (e->button() == Qt::LeftButton) press(key_at(e->position()));
	}

	void mouseMoveEvent(QMouseEvent* e) override {
		if (held_ < 0) return;
		const int key = key_at(e->position());
		if (key >= 0 && key != held_) press(key);
	}

	void mouseReleaseEvent(QMouseEvent* e) override {
		if (e->button() == Qt::LeftButton) release();
	}

	void resizeEvent(QResizeEvent*) override {
		if (on_range) on_range();
	}

	void hideEvent(QHideEvent*) override { release(); }

private:
	int held_ = -1;
	int first_ = C3;

	static QRectF black_rect(int i, double wk, double h) {
		const double bw = wk * 0.6;
		return { (i + 1) * wk - bw / 2, 0, bw, h * 0.62 };
	}

	int key_at(QPointF pt) const {

		const int n = count(), f = first();
		const double wk = double(width() - 1) / n, h = height() - 1;

		if (pt.x() < 0 || pt.x() >= width() || pt.y() < 0 || pt.y() > h) {
			return -1;
		}

		for (int i = 0; i < n - 1; i++) {
			if (black_after(f + i) && black_rect(i, wk, h).contains(pt))
				return white_key(f + i) + 1;
		}

		return white_key(f + std::min(int(pt.x() / wk), n - 1));
	}

	void press(int key) {
		if (key < 0) return;

		held_ = key;
		update();
		if (on_press) on_press(key);
	}

	void release() {
		if (held_ < 0) return;

		held_ = -1;
		update();
		if (on_release) on_release();
	}
};

/**
 * @brief Sample buttons in rows, each with its name under it, and a "+" button
 * last (WAV files can be dragged and dropped too). The playing sample's button
 * fills from the left as it progresses (set_progress()). Click a playing sample
 * button to pause it and right-click to remove it
 */
class SamplePad : public QWidget {
public:
	std::function<void(int i)> on_click;
	std::function<void()> on_add;
	std::function<void(int i)> on_remove;
	std::function<void(const QStringList& paths)> on_drop;

	explicit SamplePad(QWidget* parent) : QWidget(parent) {
		setMouseTracking(true);
		setAcceptDrops(true);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	}

	void set_paths(const QStringList& paths) {
		paths_ = paths;
		progress_.assign(size_t(paths.size()), -1.0);
		missing_.clear();
		for (const QString& p : paths)
			missing_.push_back(!QFileInfo::exists(p));
		hover_ = pressed_ = -1;
		updateGeometry();
		update();
	}

	// How far sample @p i has played. Below 0 when it isn't
	void set_progress(int i, double done) {
		if (i < 0 || i >= int(progress_.size())) return;
		if (progress_[size_t(i)] == done) return;

		progress_[size_t(i)] = done;
		update(tile_rect(i));
	}

	double progress(int i) const {
		return i >= 0 && i < int(progress_.size()) ? progress_[size_t(i)] : -1;
	}

	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int w) const override {
		const int rows = (count() + columns(w) - 1) / columns(w);
		return 2 * MARGIN + rows * cell_h() - GAP;
	}

	QSize sizeHint() const override {
		return { 6 * (TILE + GAP), heightForWidth(6 * (TILE + GAP)) };
	}

	QSize minimumSizeHint() const override {
		return { TILE + 2 * MARGIN, cell_h() + 2 * MARGIN };
	}

protected:
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QPalette& pal = palette();

		QFont small = font();
		small.setPointSizeF(std::max(7.0, font().pointSizeF() - 1));
		p.setFont(small);
		const QFontMetrics fm(small);

		for (int i = 0; i < count(); i++) {
			const QRect r = tile_rect(i);
			const bool add = i == int(paths_.size());
			const double done = add ? -1 : progress_[size_t(i)];

			QStyleOptionToolButton opt;
			opt.initFrom(this);
			opt.rect = r;
			opt.subControls = QStyle::SC_ToolButton;
			opt.toolButtonStyle = Qt::ToolButtonTextOnly;
			opt.state &= ~(QStyle::State_MouseOver | QStyle::State_HasFocus);
			opt.state |= QStyle::State_Raised;
			if (i == hover_) opt.state |= QStyle::State_MouseOver;
			if (i == pressed_) {
				opt.state |= QStyle::State_Sunken;
				opt.activeSubControls = QStyle::SC_ToolButton;
			}
			if (done >= 0) opt.state |= QStyle::State_On;
			style()->drawComplexControl(QStyle::CC_ToolButton, &opt, &p, this);

			// Progress: a faint fill from the left
			if (done >= 0) {
				QColor fill = pal.color(QPalette::Highlight);
				fill.setAlpha(70);
				const QRect in = r.adjusted(1, 1, -1, -1);
				p.fillRect(
					QRect(in.x(), in.y(), int(in.width() * std::min(done, 1.0)),
						in.height()),
					fill);
			}

			const QPointF c = QRectF(r).center();
			if (add) { // a cross
				p.setPen(QPen(pal.color(QPalette::ButtonText), 2));
				p.drawLine(c - QPointF(8, 0), c + QPointF(8, 0));
				p.drawLine(c - QPointF(0, 8), c + QPointF(0, 8));
				continue;
			}

			// A play triangle, or a stop square while it plays
			p.setPen(Qt::NoPen);
			p.setBrush(pal.color(
				missing_[size_t(i)] ? QPalette::Mid : QPalette::ButtonText));
			if (done >= 0) p.drawRect(QRectF(c.x() - 6, c.y() - 6, 12, 12));
			else
				p.drawPolygon(QPolygonF({ c + QPointF(-5, -8),
					c + QPointF(9, 0), c + QPointF(-5, 8) }));

			// The name under it
			const QRect label = label_rect(i);
			p.setFont(small);
			p.setPen(pal.color(
				missing_[size_t(i)] ? QPalette::Mid : QPalette::Text));
			p.drawText(label, Qt::AlignHCenter | Qt::AlignTop,
				fm.elidedText(name(i), Qt::ElideMiddle, label.width()));
		}
	}

	void mouseMoveEvent(QMouseEvent* e) override {
		const int i = tile_at(e->position().toPoint());
		if (i != hover_) {
			hover_ = i;
			setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}
	void leaveEvent(QEvent*) override {
		hover_ = -1;
		update();
	}
	void mousePressEvent(QMouseEvent* e) override {
		if (e->button() != Qt::LeftButton) return;
		pressed_ = tile_at(e->position().toPoint());
		update();
	}
	void mouseReleaseEvent(QMouseEvent* e) override {
		if (e->button() != Qt::LeftButton) return;
		const int i = tile_at(e->position().toPoint());
		const int was = pressed_;
		pressed_ = -1;
		update();
		if (i < 0 || i != was) return; // released elsewhere: nothing
		if (i == int(paths_.size())) {
			if (on_add) on_add();
		} else if (on_click)
			on_click(i);
	}

	void contextMenuEvent(QContextMenuEvent* e) override {
		const int i = tile_at(e->pos());
		if (i < 0 || i >= int(paths_.size())) return;
		QMenu menu(this);
		QAction* remove = menu.addAction("Remove");
		QAction* reveal = menu.addAction("Show in folder");
		QAction* chosen = menu.exec(e->globalPos());
		if (chosen == remove && on_remove) on_remove(i);
		else if (chosen == reveal)
			QDesktopServices::openUrl(
				QUrl::fromLocalFile(QFileInfo(paths_[i]).absolutePath()));
	}

	bool event(QEvent* e) override {
		if (e->type() == QEvent::ToolTip) { // the full path
			auto* help = static_cast<QHelpEvent*>(e);
			const int i = tile_at(help->pos());
			if (i >= 0 && i < int(paths_.size()))
				QToolTip::showText(help->globalPos(),
					paths_[i] + (missing_[size_t(i)] ? "\n(not found)" : ""),
					this);
			else if (i == int(paths_.size()))
				QToolTip::showText(help->globalPos(),
					"Add WAV samples (or drop them here)", this);
			else
				QToolTip::hideText();
			return true;
		}
		return QWidget::event(e);
	}

	void dragEnterEvent(QDragEnterEvent* e) override {
		if (!wavs(e->mimeData()).isEmpty()) e->acceptProposedAction();
	}
	void dropEvent(QDropEvent* e) override {
		const QStringList files = wavs(e->mimeData());
		if (files.isEmpty()) return;
		e->acceptProposedAction();
		if (on_drop) on_drop(files);
	}

private:
	static constexpr int TILE = 56;	   ///< px, the square button
	static constexpr int GAP = 10;	   ///< px between cells
	static constexpr int MARGIN = 6;   ///< px around them
	static constexpr int LABEL_W = 76; ///< px, a cell's width (the name)

	QStringList paths_;
	std::vector<double> progress_;
	std::vector<bool> missing_;
	int hover_ = -1, pressed_ = -1;

	int count() const { return int(paths_.size()) + 1; } ///< and "+"

	int cell_h() const {
		return TILE + 4 + QFontMetrics(font()).height() + GAP;
	}
	int columns(int w) const {
		return std::max(1, (w - 2 * MARGIN + GAP) / (LABEL_W + GAP));
	}

	QRect cell(int i) const {
		const int cols = columns(width());
		return { MARGIN + (i % cols) * (LABEL_W + GAP),
			MARGIN + (i / cols) * cell_h(), LABEL_W, cell_h() - GAP };
	}
	QRect tile_rect(int i) const {
		const QRect c = cell(i);
		return { c.x() + (LABEL_W - TILE) / 2, c.y(), TILE, TILE };
	}
	QRect label_rect(int i) const {
		const QRect c = cell(i);
		return { c.x(), c.y() + TILE + 4, LABEL_W, c.height() - TILE - 4 };
	}
	int tile_at(QPoint pt) const {
		for (int i = 0; i < count(); i++)
			if (tile_rect(i).contains(pt)) return i;
		return -1;
	}

	QString name(int i) const {
		return QFileInfo(paths_[i]).completeBaseName();
	}

	static QStringList wavs(const QMimeData* data) {
		QStringList out;
		if (data == nullptr || !data->hasUrls()) return out;
		for (const QUrl& u : data->urls()) {
			const QString f = u.toLocalFile();
			if (f.endsWith(".wav", Qt::CaseInsensitive) ||
				f.endsWith(".wave", Qt::CaseInsensitive))
				out.push_back(f);
		}
		return out;
	}
};

} // namespace rv::qt
