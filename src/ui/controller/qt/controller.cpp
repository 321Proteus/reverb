/**
 * @file controller.cpp
 * @brief The REverb controller in Qt. Three modes:
 *  - Note: the piano plays notes, at the knob's velocity
 *  - Signal: the piano plays the waveform at the key's frequency, at the
 *    knob's level, on the main input or the sidechain
 *  - Samples: buttons play WAV files as they are, at the knob's gain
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
/// How many ms a key plays at least: a tap and release would otherwise
/// reach the engine in one block, and the release would cancel the press
constexpr int MIN_HOLD = 100;

const char* const kWaves[] = { "sine", "impulse", "noise" };
const char* const kBuses[] = { "main", "side" };

enum Mode { NOTE, SIGNAL, SAMPLES };

// The saved sample list (the host keeps it in IDA's registry), one path a
// line, and the folder the file dialog last showed
const char SAMPLES_KEY[] = "controller_samples";
const char SAMPLE_DIR_KEY[] = "controller_sample_dir";

// Kept until IDA exits; the samples are saved too
struct settings_t {
	int mode = NOTE;
	int wave = 0;
	bool side = false;
	double velocity = 0.8;
	double db = -12.0;
	double gain = 0.0;	   ///< dB, for samples
	int first = Piano::C3; ///< Lowest white key wanted, from A0
	QStringList samples;
	bool loaded = false; ///< samples read from the host
} g_set;

void send(const QString& cmd) {
	if (g_host != nullptr) g_host->send(cmd.toUtf8().constData());
}

QString load(const char* key) {
	return g_host != nullptr ? QString::fromUtf8(g_host->load(key)) : QString();
}

void save(const char* key, const QString& value) {
	if (g_host != nullptr) g_host->save(key, value.toUtf8().constData());
}

class Controller;
Controller* g_controller = nullptr; ///< The open one, for rv_qt_status

class Controller : public QWidget {
public:
	explicit Controller(QWidget* parent) : QWidget(parent) {
		g_controller = this;
		if (!g_set.loaded) {
			g_set.loaded = true;
			g_set.samples = load(SAMPLES_KEY).split('\n', Qt::SkipEmptyParts);
		}

		auto* top = new QHBoxLayout;
		top->setContentsMargins(0, 0, 0, 0);

		mode_ = new Switch({ "Note", "Signal", "Sample" }, this);
		mode_->setToolTip(
			"Note: the keys play notes. Signal: the keys play "
			"a waveform. Sample: buttons play user-defined WAV files.");
		top->addWidget(mode_);

		// Right of the mode switch in every mode: what only some modes show
		// comes after it
		level_ = new Knob(this);
		top->addWidget(level_);

		wave_ = new QComboBox(this);
		for (const char* w : kWaves)
			wave_->addItem(w);
		wave_->setToolTip("The waveform (impulse and noise have no pitch)");
		top->addWidget(wave_);

		bus_ = new Switch({ "Main", "Side" }, this);
		bus_->setToolTip("The main input, or the sidechain (every input bus "
						 "after the first)");
		top->addWidget(bus_);

		top->addStretch(1);

		// The octave buttons and the range, for the piano
		octave_ = new QWidget(this);
		auto* oct = new QHBoxLayout(octave_);
		oct->setContentsMargins(0, 0, 0, 0);
		auto* down = new QToolButton(octave_);
		down->setText("<");
		down->setToolTip("An octave down");
		auto* up = new QToolButton(octave_);
		up->setText(">");
		up->setToolTip("An octave up");
		range_ = new QLabel(octave_);
		oct->addWidget(down);
		oct->addWidget(range_);
		oct->addWidget(up);
		top->addWidget(octave_);

		piano_ = new Piano(this);
		piano_->set_first(g_set.first);

		pad_ = new SamplePad(this);
		pad_->set_paths(g_set.samples);
		auto* scroll = new QScrollArea(this);
		scroll->setWidget(pad_);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

		// The piano or the samples, by mode
		body_ = new QStackedWidget(this);
		body_->addWidget(piano_);
		body_->addWidget(scroll);

		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(6, 6, 6, 6);
		layout->addLayout(top);
		layout->addWidget(body_, 1);

		mode_->set_index(g_set.mode);
		wave_->setCurrentIndex(g_set.wave);
		bus_->set_index(g_set.side ? 1 : 0);
		show_mode();

		mode_->on_changed = [this](int mode) {
			g_set.mode = mode;
			show_mode();
		};
		bus_->on_changed = [](int i) { g_set.side = i == 1; };
		QObject::connect(wave_,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[](int i) { g_set.wave = i; });
		level_->on_changed = [](double v) {
			if (g_set.mode == SIGNAL) g_set.db = v;
			else if (g_set.mode == SAMPLES)
				g_set.gain = v;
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

		pad_->on_click = [this](int i) { click_sample(i); };
		pad_->on_add = [this] { add_samples(); };
		pad_->on_drop = [this](const QStringList& files) { add(files); };
		pad_->on_remove = [this](int i) {
			g_set.samples.removeAt(i);
			samples_changed();
		};
	}

	~Controller() override {
		if (g_controller == this) g_controller = nullptr;
	}

	/// A status line from the minihost: "clip BUS playing POS FRAMES SOURCE",
	/// "clip BUS stopped" or "reset"
	void status(const QString& line) {
		if (line == "reset") {
			for (Playing& p : playing_)
				p = {};
			show_progress();
			return;
		}

		const QStringList w = line.split(' ');
		if (w.size() < 3 || w[0] != "clip") return;
		const int bus = w[1] == "side" ? 1 : w[1] == "main" ? 0 : -1;
		if (bus < 0) return;

		Playing& p = playing_[bus];
		if (w[2] == "playing" && w.size() >= 6) {
			const double pos = w[3].toDouble(), frames = w[4].toDouble();
			p.source = line.section(' ', 5); // a path may hold spaces
			p.done = frames > 0 ? pos / frames : 0.0;
		} else
			p = {};
		show_progress();
	}

private:
	/// What plays on a bus, as the minihost last said
	struct Playing {
		QString source; ///< Empty: nothing
		double done = -1.0;
	};

	Switch *mode_, *bus_;
	QComboBox* wave_;
	QWidget* octave_;
	QLabel* range_;
	Knob* level_;
	QStackedWidget* body_;
	Piano* piano_;
	SamplePad* pad_;
	Playing playing_[2];
	int sent_mode_ = NOTE; ///< What the held key started
	bool sent_side_ = false;
	QElapsedTimer held_;	   ///< Since the last press
	int presses_ = 0;		   ///< Counts the presses, late release checks it
	bool release_due_ = false; ///< A release waits for MIN_HOLD

	void show_mode() {
		const int mode = g_set.mode;
		wave_->setVisible(mode == SIGNAL);
		bus_->setVisible(mode != NOTE);
		octave_->setVisible(mode != SAMPLES);
		body_->setCurrentIndex(mode == SAMPLES ? 1 : 0);

		if (mode == SIGNAL) {
			level_->configure("Level", -120.0, 0.0, 1.0, -12.0,
				[](double v) { return QString::number(v, 'f', 1) + " dBFS"; });
			level_->set_value(g_set.db);
			level_->setToolTip("The signal's level, -120 to 0 dBFS "
							   "(double-click: -12)");
		} else if (mode == SAMPLES) {
			level_->configure("Gain", -60.0, 12.0, 0.5, 0.0, [](double v) {
				return (v > 0 ? "+" : "") + QString::number(v, 'f', 1) + " dB";
			});
			level_->set_value(g_set.gain);
			level_->setToolTip("The samples' gain, -60 to +12 dB "
							   "(double-click: 0)");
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

	// QString::number always writes a dot: snprintf follows the locale Qt
	// set (a decimal comma in some), which the minihost can't parse
	static QString num(double v, int decimals) {
		return QString::number(v, 'f', decimals);
	}

	void press(int key) {
		if (release_due_ &&
			(sent_mode_ != g_set.mode || sent_side_ != g_set.side))
			send_release();
		release_due_ = false;
		presses_++;
		held_.start();

		sent_mode_ = g_set.mode;
		sent_side_ = g_set.side;
		const QString len = QString::number(MAX_DURATION);

		if (g_set.mode == NOTE) {
			send(QString("note %1:%2:%3")
					.arg(key)
					.arg(len, num(g_set.velocity, 2)));
			return;
		}

		const QString bus = kBuses[g_set.side ? 1 : 0];
		if (g_set.wave == 0)
			send(QString("signal %1 sine:%2:%3:%4")
					.arg(bus, len,
						num(440.0 * std::pow(2.0, (key - 69) / 12.0), 2),
						num(g_set.db, 1)));
		else
			send(QString("signal %1 %2:%3:%4")
					.arg(bus, kWaves[g_set.wave], len, num(g_set.db, 1)));
	}

	void release() {
		const qint64 left = MIN_HOLD - held_.elapsed();
		if (left <= 0) {
			send_release();
			return;
		}

		release_due_ = true;
		const int press = presses_;
		QTimer::singleShot(int(left), this, [this, press] {
			if (press != presses_ || !release_due_) return; // pressed again
			release_due_ = false;
			send_release();
		});
	}

	void send_release() {
		if (sent_mode_ == NOTE) send("note off");
		else
			send(QString("signal %1 silence").arg(kBuses[sent_side_ ? 1 : 0]));
	}

	/// Plays sample @p i, or stops it if it's playing
	void click_sample(int i) {
		const QString& path = g_set.samples[i];
		for (int bus = 0; bus < 2; bus++)
			if (playing_[bus].source == path) {
				send(QString("signal %1 silence").arg(kBuses[bus]));
				return;
			}

		// FILE:GAIN_DB, the gain only when there is one
		QString cmd =
			QString("signal %1 %2").arg(kBuses[g_set.side ? 1 : 0], path);
		if (g_set.gain != 0.0) cmd += ":" + num(g_set.gain, 1);
		send(cmd);
	}

	void add_samples() {
		const QString dir = load(SAMPLE_DIR_KEY);
		const QStringList files = QFileDialog::getOpenFileNames(this,
			"Add samples", dir, "WAV files (*.wav *.wave);;All files (*)");
		if (files.isEmpty()) return;
		save(SAMPLE_DIR_KEY, QFileInfo(files[0]).absolutePath());
		add(files);
	}

	/// Adds the files not in the list yet
	void add(const QStringList& files) {
		for (const QString& f : files) {
			const QString path =
				QDir::toNativeSeparators(QFileInfo(f).absoluteFilePath());
			if (!g_set.samples.contains(path)) g_set.samples.push_back(path);
		}
		samples_changed();
	}

	void samples_changed() {
		save(SAMPLES_KEY, g_set.samples.join('\n'));
		pad_->set_paths(g_set.samples);
		show_progress();
	}

	/// Each sample button's fill, from what plays on main and side
	void show_progress() {
		for (int i = 0; i < g_set.samples.size(); i++) {
			double done = -1.0;
			for (const Playing& p : playing_)
				if (!p.source.isEmpty() && p.source == g_set.samples[i])
					done = std::max(done, p.done);
			pad_->set_progress(i, done);
		}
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

RV_QT_EXPORT void rv_qt_status(const char* line) {
	if (g_controller != nullptr && line != nullptr)
		g_controller->status(QString::fromUtf8(line));
}
