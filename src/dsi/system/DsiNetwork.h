#pragma once
#ifdef DSI_PLATFORM

#include <string>

// Wi-Fi on the DS (DsiNetwork.cpp), in the ROM built with MULTIPLAYER=1. The
// ordinary ROM has no network code (NO_NETWORK) and these do nothing there.

#ifdef NO_NETWORK

inline bool dsiWifiConnect() { return false; }
inline void dsiWifiDisconnect() {}
inline const std::string &dsiWifiLastError()
{
	static const std::string none;
	return none;
}
inline std::string dsiWifiStatusText() { return "no network in this build"; }
inline void dsiNetworkYield() {}
inline void dsiNetworkWaitFrame() {}

#else

// dsiWifiConnect() starts the radio if need be and joins the access point in
// the console's settings; it waits up to half a minute. dsiWifiLastError()
// says why it returned false.
bool dsiWifiConnect();
void dsiWifiDisconnect();
const std::string &dsiWifiLastError();
// For the log: association state, signal, addresses.
std::string dsiWifiStatusText();

// Gives DSWiFi's own thread its turn. Once a tick while a connection is open.
void dsiNetworkYield();
// The same, and waits for the next frame.
void dsiNetworkWaitFrame();

#endif

#endif
