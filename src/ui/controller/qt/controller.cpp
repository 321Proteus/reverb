/**
 * @file controller.cpp
 * @brief The REverb controller in Qt: the mode, waveform, bus and level
 * above a piano roll, from two octaves up to 88 keys.
 *
 * No Q_OBJECT (no moc): signals are connected to lambdas, so the module only
 * needs the Qt headers
 */
#include <QtWidgets>
QT_USE_NAMESPACE

#include "rv_qt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

#ifdef _WIN32
#define RV_QT_EXPORT extern "C" __declspec(dllexport)
#else
#define RV_QT_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

const rv_qt_host_t* g_host = nullptr;

// A held key's max longest clip
constexpr int MAX_DURATION = 60000;

constexpr int WHITES_88 = 52;	  ///< A0 to C8
constexpr int MIN_WHITES = 15;	  ///< Two octaves and the top C
constexpr int MIN_KEY_WIDTH = 18; ///< px: more width shows more keys
constexpr int kC3 = 2 + 7 * 2;	  ///< White index of C3, from A0

const char* const kWaves[] = { "sine", "impulse", "noise" };

// Kept unntil IDA exit
struct settings_t {
	bool signal = false;
	int wave = 0;
	bool side = false;
	double velocity = 0.8;
	double db = -12.0;
	int first = kC3; ///< Lowest white key wanted, from A0
} g_set;

// The key of white key @p w (0 is A0, MIDI 21)
int white_key(int w) {
	static const int kSemis[7] = { 0, 2, 3, 5, 7, 8, 10 }; // A B C D E F G
	return 21 + 12 * (w / 7) + kSemis[w % 7];
}

// Whether a black key follows white key @p w (not after B or E)
bool black_after(int w) {
	const int n = w % 7;
	return n != 1 && n != 4 && w < WHITES_88 - 1;
}

QString key_name(int key) {
	static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F",
		"F#", "G", "G#", "A", "A#", "B" };
	return QString("%1%2").arg(kNames[key % 12]).arg(key / 12 - 1);
}

void send(const char* cmd) {
	if (g_host != nullptr) g_host->send(cmd);
}

class Piano : public QWidget {
public:
	std::function<void(int key)> on_press;
	std::function<void()> on_release;
	std::function<void()> on_range;

	explicit Piano(QWidget* parent) : QWidget(parent) {
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}
	~Piano() override { release(); }

	int count() const {
		return std::clamp(width() / MIN_KEY_WIDTH, MIN_WHITES, WHITES_88);
	}
	int first() const {
		return std::clamp(g_set.first, 0, WHITES_88 - count());
	}

	/// The lowest and highest keys shown
	std::pair<int, int> range() const {
		return { white_key(first()), white_key(first() + count() - 1) };
	}

	void shift(int whites) {
		g_set.first = std::clamp(first() + whites, 0, WHITES_88 - count());
		update();
		if (on_range) on_range();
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

class Controller : public QWidget {
public:
	explicit Controller(QWidget* parent) : QWidget(parent) {
		auto* top = new QHBoxLayout;
		top->setContentsMargins(0, 0, 0, 0);

		mode_ = new QComboBox(this);
		mode_->addItems({ "Note", "Signal" });
		mode_->setToolTip("Note: the keys play notes. Signal: the keys play "
						  "the waveform at their frequency.");
		top->addWidget(mode_);

		wave_ = new QComboBox(this);
		for (const char* w : kWaves)
			wave_->addItem(w);
		wave_->setToolTip("The waveform (impulse and noise have no pitch)");
		top->addWidget(wave_);

		bus_ = new QComboBox(this);
		bus_->addItems({ "main", "side" });
		bus_->setToolTip("The main input, or the sidechain (every input bus "
						 "after the first)");
		top->addWidget(bus_);

		level_label_ = new QLabel(this);
		top->addWidget(level_label_);
		level_ = new QDoubleSpinBox(this);
		top->addWidget(level_);

		top->addStretch(1);
		auto* down = new QToolButton(this);
		down->setText("<");
		down->setToolTip("An octave down");
		auto* up = new QToolButton(this);
		up->setText(">");
		up->setToolTip("An octave up");
		range_ = new QLabel(this);
		top->addWidget(down);
		top->addWidget(range_);
		top->addWidget(up);

		piano_ = new Piano(this);

		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(6, 6, 6, 6);
		layout->addLayout(top);
		layout->addWidget(piano_, 1);

		mode_->setCurrentIndex(g_set.signal ? 1 : 0);
		wave_->setCurrentIndex(g_set.wave);
		bus_->setCurrentIndex(g_set.side ? 1 : 0);
		show_mode();

		QObject::connect(mode_,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[this](int i) {
				g_set.signal = i == 1;
				show_mode();
			});
		QObject::connect(wave_,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[](int i) { g_set.wave = i; });
		QObject::connect(bus_,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[](int i) { g_set.side = i == 1; });
		QObject::connect(level_,
			QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
			[](double v) {
				if (g_set.signal) g_set.db = v;
				else
					g_set.velocity = v;
			});
		QObject::connect(
			down, &QToolButton::clicked, this, [this] { piano_->shift(-7); });
		QObject::connect(
			up, &QToolButton::clicked, this, [this] { piano_->shift(7); });

		piano_->on_press = [this](int key) { press(key); };
		piano_->on_release = [this] { release(); };
		piano_->on_range = [this] { show_range(); };
		show_range();
	}

private:
	QComboBox *mode_, *wave_, *bus_;
	QLabel *level_label_, *range_;
	QDoubleSpinBox* level_;
	Piano* piano_;
	bool sent_signal_ = false; ///< What the held key started
	bool sent_side_ = false;

	void show_mode() {
		wave_->setVisible(g_set.signal);
		bus_->setVisible(g_set.signal);
		const QSignalBlocker block(level_);

		if (g_set.signal) {
			level_label_->setText("Level");
			level_->setRange(-120.0, 0.0);
			level_->setDecimals(1);
			level_->setSingleStep(1.0);
			level_->setSuffix(" dBFS");
			level_->setValue(g_set.db);
			level_->setToolTip("The signal's level");
		} else {
			level_label_->setText("Velocity");
			level_->setRange(0.0, 1.0);
			level_->setDecimals(2);
			level_->setSingleStep(0.05);
			level_->setSuffix("");
			level_->setValue(g_set.velocity);
			level_->setToolTip("The notes' velocity, 0 to 1");
		}
	}

	void show_range() {
		const auto [lo, hi] = piano_->range();
		range_->setText(key_name(lo) + QString(" - ") + key_name(hi));
	}

	void press(int key) {
		sent_signal_ = g_set.signal;
		sent_side_ = g_set.side;

		const auto num = [](double v, int decimals) {
			return QString::number(v, 'f', decimals);
		};
		const QString len = QString::number(MAX_DURATION);
		QString cmd;

		if (!g_set.signal) {
			cmd = QString("note %1:%2:%3")
					  .arg(key)
					  .arg(len, num(g_set.velocity, 2));
		} else {
			const QString bus = g_set.side ? "side" : "main";
			if (g_set.wave == 0)
				cmd = QString("signal %1 sine:%2:%3:%4")
						  .arg(bus, len,
							  num(440.0 * std::pow(2.0, (key - 69) / 12.0), 2),
							  num(g_set.db, 1));
			else
				cmd = QString("signal %1 %2:%3:%4")
						  .arg(bus, kWaves[g_set.wave], len, num(g_set.db, 1));
		}
		send(cmd.toUtf8().constData());
	}

	void release() {
		if (!sent_signal_) send("note off");
		else
			send(sent_side_ ? "signal side silence" : "signal main silence");
	}
};

} // namespace

RV_QT_EXPORT const char* rv_qt_controller(
	void* parent, const rv_qt_host_t* host) {

	if (host == nullptr || host->version != RV_QT_API_VERSION)
		return "the plugin and reverb-qt don't match";

	// IDA's Qt must be the one the module was built for
	static char err[160];
	const QVersionNumber runtime = QVersionNumber::fromString(qVersion());
	if (runtime.majorVersion() != QT_VERSION_MAJOR ||
		runtime.minorVersion() != QT_VERSION_MINOR) {
		std::snprintf(err, sizeof(err),
			"reverb-qt was built for Qt %d.%d, IDA runs Qt %s",
			QT_VERSION_MAJOR, QT_VERSION_MINOR, qVersion());
		return err;
	}

	auto* box = static_cast<QWidget*>(parent);
	if (box == nullptr) return "no container";
	g_host = host;

	auto* layout = new QVBoxLayout(box);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(new Controller(box));
	return nullptr;
}
