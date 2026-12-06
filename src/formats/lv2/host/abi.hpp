#pragma once
/**
 * @file abi.hpp
 * @brief The part of the LV2 ABI reverb-minihost calls, declared from
 * the LV2 headers (lv2/core/lv2.h, lv2/urid, lv2/options, lv2/log, lv2/atom)
 */
#include <cstdarg>
#include <cstddef>
#include <cstdint>

namespace rv::lv2::abi {

typedef void* LV2_Handle;

struct LV2_Feature {
	const char* URI;
	void* data;
};

struct LV2_Descriptor {
	const char* URI;
	LV2_Handle (*instantiate)(const LV2_Descriptor* descriptor,
		double sample_rate, const char* bundle_path,
		const LV2_Feature* const* features);
	void (*connect_port)(LV2_Handle instance, uint32_t port, void* data);
	void (*activate)(LV2_Handle instance);
	void (*run)(LV2_Handle instance, uint32_t sample_count);
	void (*deactivate)(LV2_Handle instance);
	void (*cleanup)(LV2_Handle instance);
	const void* (*extension_data)(const char* uri);
};

typedef const LV2_Descriptor* (*LV2_Descriptor_Function)(uint32_t index);

typedef void* LV2_Lib_Handle;

struct LV2_Lib_Descriptor {
	LV2_Lib_Handle handle;
	uint32_t size;
	void (*cleanup)(LV2_Lib_Handle handle);
	const LV2_Descriptor* (*get_plugin)(LV2_Lib_Handle handle, uint32_t index);
};

typedef const LV2_Lib_Descriptor* (*LV2_Lib_Descriptor_Function)(
	const char* bundle_path, const LV2_Feature* const* features);

typedef uint32_t LV2_URID;

struct LV2_URID_Map {
	void* handle;
	LV2_URID (*map)(void* handle, const char* uri);
};

struct LV2_URID_Unmap {
	void* handle;
	const char* (*unmap)(void* handle, LV2_URID urid);
};

enum LV2_Options_Context : int {
	LV2_OPTIONS_INSTANCE,
	LV2_OPTIONS_RESOURCE,
	LV2_OPTIONS_BLANK,
	LV2_OPTIONS_PORT
};

struct LV2_Options_Option {
	LV2_Options_Context context;
	uint32_t subject;
	LV2_URID key;
	uint32_t size;
	LV2_URID type;
	const void* value;
};

struct LV2_Log_Log {
	void* handle;
	int (*printf)(void* handle, LV2_URID type, const char* fmt, ...);
	int (*vprintf)(void* handle, LV2_URID type, const char* fmt, va_list ap);
};

enum LV2_Worker_Status : int {
	LV2_WORKER_SUCCESS,
	LV2_WORKER_ERR_UNKNOWN,
	LV2_WORKER_ERR_NO_SPACE
};

typedef void* LV2_Worker_Respond_Handle;
typedef LV2_Worker_Status (*LV2_Worker_Respond_Function)(
	LV2_Worker_Respond_Handle handle, uint32_t size, const void* data);

struct LV2_Worker_Interface {
	LV2_Worker_Status (*work)(LV2_Handle instance,
		LV2_Worker_Respond_Function respond, LV2_Worker_Respond_Handle handle,
		uint32_t size, const void* data);
	LV2_Worker_Status (*work_response)(
		LV2_Handle instance, uint32_t size, const void* body);
	LV2_Worker_Status (*end_run)(LV2_Handle instance);
};

struct LV2_Worker_Schedule {
	void* handle;
	LV2_Worker_Status (*schedule_work)(
		void* handle, uint32_t size, const void* data);
};

enum LV2_State_Status : int {
	LV2_STATE_SUCCESS,
	LV2_STATE_ERR_UNKNOWN,
	LV2_STATE_ERR_BAD_TYPE,
	LV2_STATE_ERR_BAD_FLAGS,
	LV2_STATE_ERR_NO_FEATURE,
	LV2_STATE_ERR_NO_PROPERTY,
	LV2_STATE_ERR_NO_SPACE
};

enum LV2_State_Flags : uint32_t {
	LV2_STATE_IS_POD = 1,
	LV2_STATE_IS_PORTABLE = 2,
	LV2_STATE_IS_NATIVE = 4
};

typedef void* LV2_State_Handle;

typedef LV2_State_Status (*LV2_State_Store_Function)(LV2_State_Handle handle,
	uint32_t key, const void* value, size_t size, uint32_t type,
	uint32_t flags);

typedef const void* (*LV2_State_Retrieve_Function)(LV2_State_Handle handle,
	uint32_t key, size_t* size, uint32_t* type, uint32_t* flags);

struct LV2_State_Interface {
	LV2_State_Status (*save)(LV2_Handle instance,
		LV2_State_Store_Function store, LV2_State_Handle handle, uint32_t flags,
		const LV2_Feature* const* features);
	LV2_State_Status (*restore)(LV2_Handle instance,
		LV2_State_Retrieve_Function retrieve, LV2_State_Handle handle,
		uint32_t flags, const LV2_Feature* const* features);
};

struct LV2_Atom {
	uint32_t size; ///< Of the body, after this header
	uint32_t type;
};

struct LV2_Atom_Event {
	int64_t frames; ///< Time stamp, in frames from the start of the block
	LV2_Atom body;
};

struct LV2_Atom_Object_Body {
	uint32_t id;
	uint32_t otype;
};

struct LV2_Atom_Property_Body {
	uint32_t key;
	uint32_t context;
	LV2_Atom value;
};

struct LV2_Atom_Sequence_Body {
	uint32_t unit;
	uint32_t pad;
};

struct LV2_Atom_Sequence {
	LV2_Atom atom;
	LV2_Atom_Sequence_Body body;
};

// The URIs

#define RV_LV2_NS "http://lv2plug.in/ns/"

constexpr const char* kUridMap = RV_LV2_NS "ext/urid#map";
constexpr const char* kUridUnmap = RV_LV2_NS "ext/urid#unmap";
constexpr const char* kOptions = RV_LV2_NS "ext/options#options";
constexpr const char* kLog = RV_LV2_NS "ext/log#log";
constexpr const char* kWorkerSchedule = RV_LV2_NS "ext/worker#schedule";
constexpr const char* kWorkerInterface = RV_LV2_NS "ext/worker#interface";
constexpr const char* kStateInterface = RV_LV2_NS "ext/state#interface";
constexpr const char* kBoundedBlockLength =
	RV_LV2_NS "ext/buf-size#boundedBlockLength";

constexpr const char* kMinBlockLength = RV_LV2_NS "ext/buf-size#minBlockLength";
constexpr const char* kMaxBlockLength = RV_LV2_NS "ext/buf-size#maxBlockLength";
constexpr const char* kNominalBlockLength =
	RV_LV2_NS "ext/buf-size#nominalBlockLength";
constexpr const char* kSequenceSize = RV_LV2_NS "ext/buf-size#sequenceSize";
constexpr const char* kSampleRate = RV_LV2_NS "ext/parameters#sampleRate";

constexpr const char* kAtomInt = RV_LV2_NS "ext/atom#Int";
constexpr const char* kAtomFloat = RV_LV2_NS "ext/atom#Float";
constexpr const char* kAtomSequence = RV_LV2_NS "ext/atom#Sequence";
constexpr const char* kAtomChunk = RV_LV2_NS "ext/atom#Chunk";
constexpr const char* kAtomLong = RV_LV2_NS "ext/atom#Long";
constexpr const char* kAtomDouble = RV_LV2_NS "ext/atom#Double";
constexpr const char* kAtomObject = RV_LV2_NS "ext/atom#Object";

constexpr const char* kMidiEvent = RV_LV2_NS "ext/midi#MidiEvent";

constexpr const char* kTimePosition = RV_LV2_NS "ext/time#Position";
constexpr const char* kTimeFrame = RV_LV2_NS "ext/time#frame";
constexpr const char* kTimeSpeed = RV_LV2_NS "ext/time#speed";
constexpr const char* kTimeBar = RV_LV2_NS "ext/time#bar";
constexpr const char* kTimeBarBeat = RV_LV2_NS "ext/time#barBeat";
constexpr const char* kTimeBeat = RV_LV2_NS "ext/time#beat";
constexpr const char* kTimeBeatUnit = RV_LV2_NS "ext/time#beatUnit";
constexpr const char* kTimeBeatsPerBar = RV_LV2_NS "ext/time#beatsPerBar";
constexpr const char* kTimeBeatsPerMinute = RV_LV2_NS "ext/time#beatsPerMinute";

constexpr const char* kLogError = RV_LV2_NS "ext/log#Error";
constexpr const char* kLogWarning = RV_LV2_NS "ext/log#Warning";
constexpr const char* kLogNote = RV_LV2_NS "ext/log#Note";
constexpr const char* kLogTrace = RV_LV2_NS "ext/log#Trace";

#undef RV_LV2_NS

} // namespace rv::lv2::abi
