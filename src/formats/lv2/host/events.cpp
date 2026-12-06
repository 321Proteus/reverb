/**
 * @file events.cpp
 * @brief Atom sequences: the transport and the notes of a block
 */
#include "events.hpp"
#include "features.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace rv::lv2 {

using namespace abi;

namespace {

/// Atoms are padded to 8 bytes
uint32_t pad8(uint32_t n) { return (n + 7) & ~7u; }

/**
 * @brief Builds an atom:Object in a fixed buffer, property by property
 */
class Object {
public:
	Object(LV2_URID object_type, LV2_URID otype) {
		atom()->type = object_type;
		atom()->size = sizeof(LV2_Atom_Object_Body);
		auto* body = (LV2_Atom_Object_Body*)(atom() + 1);
		body->id = 0;
		body->otype = otype;
	}

	template <class T> void add(LV2_URID key, LV2_URID type, T value) {
		const uint32_t at = sizeof(LV2_Atom) + atom()->size;
		const uint32_t size = sizeof(LV2_Atom_Property_Body) + pad8(sizeof(T));
		if (at + size > sizeof buf_) return;

		uint8_t* p = (uint8_t*)buf_ + at;
		std::memset(p, 0, size);
		auto* prop = (LV2_Atom_Property_Body*)p;
		prop->key = key;
		prop->context = 0;
		prop->value = { uint32_t(sizeof(T)), type };
		std::memcpy(prop + 1, &value, sizeof(T));
		atom()->size += size;
	}

	LV2_Atom* atom() { return (LV2_Atom*)buf_; }

private:
	uint64_t buf_[32] = {}; ///< 256 bytes: 9 properties of 24 at most
};

} // namespace

Sequence::Sequence(void* buf, uint32_t capacity, LV2_URID sequence_type)
	: seq_((LV2_Atom_Sequence*)buf), capacity_(capacity) {
	seq_->atom.type = sequence_type;
	seq_->atom.size = sizeof(LV2_Atom_Sequence_Body);
	seq_->body = {}; // unit 0: time stamps in frames
}

bool Sequence::add(
	int64_t frames, LV2_URID type, const void* body, uint32_t size) {
	const uint32_t event = pad8(sizeof(LV2_Atom_Event) + size);
	if (sizeof(LV2_Atom) + seq_->atom.size + event > capacity_) return false;

	uint8_t* p = (uint8_t*)&seq_->body + seq_->atom.size;
	std::memset(p, 0, event);
	auto* e = (LV2_Atom_Event*)p;
	e->frames = frames;
	e->body = { size, type };
	std::memcpy(e + 1, body, size);
	seq_->atom.size += event;
	return true;
}

Events::Events(Features& f) {
	sequence_ = f.map(kAtomSequence);
	object_ = f.map(kAtomObject);
	midi_event_ = f.map(kMidiEvent);
	long_ = f.map(kAtomLong);
	float_ = f.map(kAtomFloat);
	double_ = f.map(kAtomDouble);
	int_ = f.map(kAtomInt);
	position_ = f.map(kTimePosition);
	frame_ = f.map(kTimeFrame);
	speed_ = f.map(kTimeSpeed);
	bar_ = f.map(kTimeBar);
	bar_beat_ = f.map(kTimeBarBeat);
	beat_ = f.map(kTimeBeat);
	beat_unit_ = f.map(kTimeBeatUnit);
	beats_per_bar_ = f.map(kTimeBeatsPerBar);
	bpm_ = f.map(kTimeBeatsPerMinute);
}

bool Events::position(Sequence& seq, const host::Block& b) const {
	// Playing, in 4/4, as the CLAP and VST3 hosts tell it
	const double beats = b.ppq();
	const int64_t bar = int64_t(std::floor(beats / 4.0));

	Object o(object_, position_);
	o.add<int64_t>(frame_, long_, b.sample_pos);
	o.add<float>(speed_, float_, 1.f);
	o.add<int64_t>(bar_, long_, bar);
	o.add<float>(bar_beat_, float_, float(beats - double(bar) * 4.0));
	o.add<double>(beat_, double_, beats);
	o.add<int32_t>(beat_unit_, int_, 4);
	o.add<float>(beats_per_bar_, float_, 4.f);
	o.add<float>(bpm_, float_, float(b.tempo));

	const LV2_Atom* a = o.atom();
	return seq.add(0, a->type, a + 1, a->size);
}

uint32_t Events::write(void* buf, uint32_t capacity, const host::Block& b,
	bool time, bool midi) const {
	Sequence seq(buf, capacity, sequence_);
	uint32_t dropped = 0;

	if (time && !position(seq, b)) dropped++;

	if (midi)
		for (size_t i = 0; i < b.num_notes; i++) {
			const host::NoteEvent& n = b.notes[i];
			const int vel =
				std::clamp(int(std::lround(n.velocity * 127)), 1, 127);
			const uint8_t msg[3] = { uint8_t(n.on ? 0x90 : 0x80),
				uint8_t(std::clamp<int>(n.key, 0, 127)),
				uint8_t(n.on ? vel : 64) };
			if (!seq.add(n.offset, midi_event_, msg, sizeof msg)) dropped++;
		}

	return dropped;
}

} // namespace rv::lv2
