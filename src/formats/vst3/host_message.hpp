#pragma once
/**
 * @file host_message.hpp
 * @brief Messages between a VST3 component and its controller: the host
 * creates them (IMessage, IAttributeList) and passes them on, logging each
 * one with its attributes
 */
#include "host_abi.hpp"

namespace rv::vst3::abi {

/**
 * @brief IHostApplication::createInstance: a new IMessage or IAttributeList
 * in @p obj, or kNoInterface for anything else
 */
tresult create_host_object(const char* cid, const char* iid, void** obj);

/**
 * @brief Connects @p component and @p controller through the host: each gets
 * a relay as its peer, which logs what it's sent and passes it on
 */
void connect_through_host(
	IConnectionPoint* component, IConnectionPoint* controller);

/** @brief Undoes connect_through_host() */
void disconnect_through_host(
	IConnectionPoint* component, IConnectionPoint* controller);

} // namespace rv::vst3::abi
