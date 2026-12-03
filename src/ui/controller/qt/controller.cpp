/**
 * @file controller.cpp
 * @brief The REverb controller in Qt: the mode, waveform, bus and level
 * above a piano roll, from two octaves up to 88 keys.
 *
 * No Q_OBJECT (no moc): signals are connected to lambdas, so the module only
 * needs the Qt headers
 */
#include "components.hpp"
#include "rv_qt.h"
#include <cmath>
#include <cstdio>

#ifdef _WIN32
#define RV_QT_EXPORT extern "C" __declspec(dllexport)
#else
#define RV_QT_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

using namespace rv::qt;

const rv_qt_host_t* g_host = nullptr;

// A held key's max longest clip
constexpr int MAX_DURATION = 60000;

const char* const kWaves[] = { "sine", "impulse", "noise" };

// Kept unntil IDA exit
struct settings_t {
	bool signal = false;
	int wave = 0;
	bool side = false;
	double velocity = 0.8;
	double db = -12.0;
	int first = Piano::C3; ///< Lowest white key wanted, from A0
} g_set;

void send(const char* cmd) {
	if (g_host != nullptr) g_host->send(cmd);
}

class Controller : public QWidget {
public:
	explicit Controller(QWidget* parent) : QWidget(parent) {
		auto* top = new QHBoxLayout;
		top->setContentsMargins(0, 0, 0, 0);

		mode_ = new Toggle("Note", "Signal", this);
		mode_->setToolTip("Note: the keys play notes. Signal: the keys play "
						  "the waveform at their frequency.");
		top->addWidget(mode_);

		// Right of the mode switch in both modes: what only signal mode shows
		// comes after it
		level_ = new Knob(this);
		top->addWidget(level_);

		wave_ = new QComboBox(this);
		for (const char* w : kWaves)
			wave_->addItem(w);
		wave_->setToolTip("The waveform (impulse and noise have no pitch)");
		top->addWidget(wave_);

		bus_ = new Toggle("Main", "Side", this);
		bus_->setToolTip("The main input, or the sidechain (every input bus "
						 "after the first)");
		top->addWidget(bus_);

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
		piano_->set_first(g_set.first);

		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(6, 6, 6, 6);
		layout->addLayout(top);
		layout->addWidget(piano_, 1);

		mode_->set_on(g_set.signal);
		wave_->setCurrentIndex(g_set.wave);
		bus_->set_on(g_set.side);
		show_mode();

		mode_->on_toggled = [this](bool signal) {
			g_set.signal = signal;
			show_mode();
		};
		bus_->on_toggled = [](bool side) { g_set.side = side; };
		QObject::connect(wave_,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[](int i) { g_set.wave = i; });
		level_->on_changed = [](double v) {
			if (g_set.signal) g_set.db = v;
			else
				g_set.velocity = v;
		};
		QObject::connect(
			down, &QToolButton::clicked, this, [this] { piano_->shift(-7); });
		QObject::connect(
			up, &QToolButton::clicked, this, [this] { piano_->shift(7); });

		piano_->on_press = [this](int key) { press(key); };
		piano_->on_release = [this] { release(); };
		piano_->on_range = [this] {
			g_set.first = piano_->wanted_first();
			show_range();
		};
		show_range();
	}

private:
	Toggle *mode_, *bus_;
	QComboBox* wave_;
	QLabel* range_;
	Knob* level_;
	Piano* piano_;
	bool sent_signal_ = false; ///< What the held key started
	bool sent_side_ = false;

	void show_mode() {
		wave_->setVisible(g_set.signal);
		bus_->setVisible(g_set.signal);
		if (g_set.signal) {
			level_->configure("Level", -120.0, 0.0, 1.0, -12.0,
				[](double v) { return QString::number(v, 'f', 1) + " dBFS"; });
			level_->set_value(g_set.db);
			level_->setToolTip("The signal's level, -120 to 0 dBFS "
							   "(double-click: -12)");
		} else {
			level_->configure("Velocity", 0.0, 1.0, 0.01, 0.8,
				[](double v) { return QString::number(v, 'f', 2); });
			level_->set_value(g_set.velocity);
			level_->setToolTip("The notes' velocity, 0 to 1 (double-click: "
							   "0.80)");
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
