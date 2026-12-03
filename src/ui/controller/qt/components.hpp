#pragma once

/**
 * @file components.hpp
 * @brief The controller's building blocks: a two-way switch, a knob and a piano
 */
#include <QtWidgets>
QT_USE_NAMESPACE

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace rv::qt {

// A key's name, C4 = 60 ("C#3")
inline QString key_name(int key) {
	static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F",
		"F#", "G", "G#", "A", "A#", "B" };
	return QString("%1%2").arg(kNames[key % 12]).arg(key / 12 - 1);
}

/**
 * @brief A simple two-way switch in the classic IDA style
 */
class Toggle : public QWidget {
public:
	std::function<void(bool on)> on_toggled; ///< on: the right button

	Toggle(const QString& off, const QString& on, QWidget* parent)
		: QWidget(parent) {

		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* group = new QButtonGroup(this);
		group->setExclusive(true);

		const QString labels[2] = { off, on };
		for (int i = 0; i < 2; i++) {
			buttons_[i] = new QToolButton(this);
			buttons_[i]->setText(labels[i]);
			buttons_[i]->setCheckable(true);
			buttons_[i]->setToolButtonStyle(Qt::ToolButtonTextOnly);
			group->addButton(buttons_[i], i);
			layout->addWidget(buttons_[i]);
		}

		buttons_[0]->setChecked(true);

		QObject::connect(group, &QButtonGroup::idClicked, this, [this](int id) {
			const bool now = id == 1;
			if (now == on_) return;
			on_ = now;
			if (on_toggled) on_toggled(now);
		});
	}

	bool on() const { return on_; }

	// Sets it without calling on_toggled
	void set_on(bool on) {
		on_ = on;
		buttons_[on ? 1 : 0]->setChecked(true);
	}

	void setToolTip(const QString& tip) {
		for (QToolButton* b : buttons_)
			b->setToolTip(tip);
	}

private:
	QToolButton* buttons_[2];
	bool on_ = false;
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

} // namespace rv::qt
