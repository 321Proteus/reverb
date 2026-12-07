#pragma once
/**
 * @file events.hpp
 * @brief What goes into an LV2 plugin's atom inputs each block: the transport
 * as a time:Position object, and the notes as MIDI events
 */
#include "abi.hpp"
#include "minihost/host.hpp"
#include <cstdint>

namespace rv::lv2 {

class Features;

/**
 * @brief Appends events to an atom:Sequence in a port's buffer
 */
class Sequence {
public:
	/// Appends to the sequence in @p buf, which holds @p capacity bytes
	Sequence(void* buf, uint32_t capacity);

	/// Starts an empty sequence in @p buf
	static void start(void* buf, abi::LV2_URID sequence_type);

	/// Appends an event of @p type with the @p size bytes of @p body, false
	/// if it doesn't fit
	bool add(
		int64_t frames, abi::LV2_URID type, const void* body, uint32_t size);

private:
	abi::LV2_Atom_Sequence* seq_;
	uint32_t capacity_;
};

/**
 * @brief Writes a block's transport and notes into atom inputs
 */
class Events {
public:
	/// Maps the URIDs it writes with
	explicit Events(Features& features);

	/**
	 * @brief Appends to the atom input @p buf (@p capacity bytes, a
	 * sequence started) for block @p b: the position with @p time, then the
	 * notes with @p midi
	 * @return the number of events that didn't fit
	 */
	uint32_t write(void* buf, uint32_t capacity, const host::Block& b,
		bool time, bool midi) const;

private:
	/// The time:Position object of @p b into @p seq
	bool position(Sequence& seq, const host::Block& b) const;

	abi::LV2_URID object_, midi_event_;
	abi::LV2_URID long_, float_, double_, int_;
	abi::LV2_URID position_, frame_, speed_, bar_, bar_beat_, beat_, beat_unit_,
		beats_per_bar_, bpm_;
};

} // namespace rv::lv2
