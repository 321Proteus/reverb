#pragma once

/**
 * @file rv_qt.h
 * @brief The C interface between the REverb plugin and its Qt module
 * (reverb-qt). The module is built against IDA's own Qt (a namespaced build
 * whose version follows the IDA release); the plugin has no Qt dependency and
 * loads the module only when IDA's GUI runs.
 */

#define RV_QT_API_VERSION 2

/** @brief What the plugin gives the module */
typedef struct rv_qt_host_t {
	int version; ///< RV_QT_API_VERSION
	// Sends a command to reverb-minihost; 0 if it isn't connected
	int (*send)(const char* command);
	// A saved setting (IDA's registry, every database), "" if none; valid
	// until the next call
	const char* (*load)(const char* key);
	// Saves a setting (UTF-8)
	void (*save)(const char* key, const char* value);
} rv_qt_host_t;

/**
 * @brief Fills @p parent (a QWidget*: the TWidget* of an IDA container) with
 * the controller.
 *
 * @return Null, or why it couldn't (for example a Qt version mismatch)
 */
typedef const char* (*rv_qt_controller_fn)(
	void* parent, const rv_qt_host_t* host);

/// The exported name of the rv_qt_controller_fn
#define RV_QT_CONTROLLER "rv_qt_controller"

/**
 * @brief A status line from reverb-minihost (its "@" lines, without the "@"),
 * such as "clip main playing POS FRAMES SOURCE".
 *
 * "reset" when it disconnects.
 * Ignored while the controller is closed.
 */
typedef void (*rv_qt_status_fn)(const char* line);

// The exported name of the rv_qt_status_fn
#define RV_QT_STATUS "rv_qt_status"
