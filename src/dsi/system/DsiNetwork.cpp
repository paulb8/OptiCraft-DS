#if defined(DSI_PLATFORM) && !defined(NO_NETWORK)

// Sockets for the DS, over DSWiFi (its lwIP build): what multiplayer needs,
// a TCP connection to a server.
//
// The console joins the access point saved in its own Wi-Fi settings (the
// ones a Nintendo WFC game's setup screen writes). A DS or DS Lite can only
// join an open or WEP network; a DSi in DSi mode can also join WPA ones.
//
// Nothing here runs on another thread: there are none. DSWiFi does its own
// work from an interrupt and a cooperative thread, which gets its turn
// whenever this code waits (cothread_yield*), and the game asks for whatever
// has arrived once a tick (NetworkManager::processReadPackets).

#include "dsi/system/DsiNetwork.h"
#include "java/JavaNetwork.h"
#include "java/System.h"
#include "platform/Log.h"

#include <nds.h>
#include <dswifi9.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <istream>
#include <ostream>
#include <streambuf>

namespace
{
bool g_wifiStarted = false;
std::string g_wifiError;

// Lets DSWiFi's own thread run and waits for the next frame.
void waitAFrame()
{
	cothread_yield_irq(IRQ_VBLANK);
}
}

void dsiNetworkWaitFrame()
{
	waitAFrame();
}

void dsiNetworkYield()
{
	if (g_wifiStarted)
		cothread_yield();
}

const std::string &dsiWifiLastError()
{
	return g_wifiError;
}

std::string dsiWifiStatusText()
{
	if (!g_wifiStarted)
		return "wifi off";
	in_addr gateway, mask, dns1, dns2;
	const in_addr ip = Wifi_GetIPInfo(&gateway, &mask, &dns1, &dns2);
	char text[160];
	std::snprintf(text, sizeof(text), "assoc %d ip %08x gw %08x rssi %d rx %u tx %u rxq %u txq %u", Wifi_AssocStatus(),
		(unsigned)ip.s_addr, (unsigned)gateway.s_addr, Wifi_GetData(WIFIGETDATA_RSSI, 0, nullptr),
		(unsigned)Wifi_GetStats(WSTAT_RXPACKETS), (unsigned)Wifi_GetStats(WSTAT_TXPACKETS),
		(unsigned)Wifi_GetStats(WSTAT_RXQUEUEDPACKETS), (unsigned)Wifi_GetStats(WSTAT_TXQUEUEDPACKETS));
	return text;
}

bool dsiWifiConnect()
{
	g_wifiError.clear();
	if (!g_wifiStarted)
	{
		// INIT_ONLY: joining is started below, so that it can be waited for
		// with a time limit of our own.
		if (!Wifi_InitDefault(INIT_ONLY | WIFI_ATTEMPT_DSI_MODE))
		{
			g_wifiError = "Wi-Fi could not be started";
			return false;
		}
		g_wifiStarted = true;
	}
	if (Wifi_AssocStatus() == ASSOCSTATUS_ASSOCIATED)
		return true;

	MC_LOG_INFO("dsi", "wifi: joining the access point in the console's settings\n");
	Wifi_AutoConnect();
	const long_t startMs = System::currentTimeMillis();
	int status = ASSOCSTATUS_DISCONNECTED;
	while (System::currentTimeMillis() - startMs < 30000)
	{
		status = Wifi_AssocStatus();
		if (status == ASSOCSTATUS_ASSOCIATED || status == ASSOCSTATUS_CANNOTCONNECT)
			break;
		waitAFrame();
	}
	if (status != ASSOCSTATUS_ASSOCIATED)
	{
		g_wifiError = status == ASSOCSTATUS_CANNOTCONNECT
			? "No Wi-Fi: check the console's connection settings"
			: "No Wi-Fi: the access point did not answer";
		MC_LOG_ERROR("dsi", "wifi: %s (status %d)\n", g_wifiError.c_str(), status);
		Wifi_DisconnectAP();
		return false;
	}
	const u32 ip = Wifi_GetIP();
	MC_LOG_INFO("dsi", "wifi: connected, address %u.%u.%u.%u\n", (unsigned)(ip & 255), (unsigned)((ip >> 8) & 255),
		(unsigned)((ip >> 16) & 255), (unsigned)(ip >> 24));
	return true;
}

void dsiWifiDisconnect()
{
	// Nothing to do: once started, the link stays up until the game ends.
	// DSWiFi v1.24 cannot be shut down while its IP stack runs
	// (wifi_lwip_deinit() is a libndsCrash()); Wifi_Deinit() called anyway
	// refused while the radio was still on, and the next Wifi_InitDefault()
	// stopped on an assertion (the second visit to the Multiplayer screen).
	// Switching only the radio off with Wifi_DisableWifi() was tried too: the
	// next Wifi_AutoConnect() then failed at once (status CANNOTCONNECT).
	// The cost is the radio's battery draw on the menus after playing online.
}

namespace JavaNetwork
{
namespace
{

class DsiSocket final : public Socket
{
public:
	~DsiSocket() override { release(); }

	bool connect(const std::string &host, int port) override
	{
		release();
		remoteAddress = host + ":" + std::to_string(port);
		received = sent = 0;
		if (port < 1 || port > 65535 || !dsiWifiConnect())
			return false;

		sockaddr_in target;
		std::memset(&target, 0, sizeof(target));
		target.sin_family = AF_INET;
		target.sin_port = htons(static_cast<u16>(port));
		if (inet_aton(host.c_str(), &target.sin_addr) == 0)
		{
			hostent *resolved = gethostbyname(host.c_str());
			if (resolved == nullptr || resolved->h_addr_list == nullptr || resolved->h_addr_list[0] == nullptr)
			{
				MC_LOG_ERROR("dsi", "net: no address for %s\n", host.c_str());
				return false;
			}
			std::memcpy(&target.sin_addr, resolved->h_addr_list[0], sizeof(target.sin_addr));
		}

		fd = ::socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0)
			return false;
		if (::connect(fd, reinterpret_cast<sockaddr *>(&target), sizeof(target)) < 0)
		{
			MC_LOG_ERROR("dsi", "net: %s refused the connection (errno %d)\n", remoteAddress.c_str(), errno);
			release();
			return false;
		}
		// From here on nothing may wait for the server: the game has frames
		// to draw.
		int nonBlocking = 1;
		::ioctl(fd, FIONBIO, &nonBlocking);
		closing = false;
		MC_LOG_INFO("dsi", "net: connected to %s\n", remoteAddress.c_str());
		return true;
	}

	// Bytes that have arrived, 0 for none yet, -1 once the connection is gone.
	int read(char *buffer, int length) override
	{
		if (fd < 0 || closing || buffer == nullptr || length <= 0)
			return -1;
		const int count = ::recv(fd, buffer, length, MSG_DONTWAIT);
		if (count > 0)
		{
			received += static_cast<std::size_t>(count);
			return count;
		}
		if (count < 0 && (errno == EWOULDBLOCK || errno == EAGAIN))
			return 0;
		return -1; // 0 from recv() is the server closing
	}

	bool write(const char *buffer, int length) override
	{
		if (fd < 0 || closing || buffer == nullptr)
			return false;
		int offset = 0;
		const long_t startMs = System::currentTimeMillis();
		while (offset < length)
		{
			const int count = ::send(fd, buffer + offset, length - offset, 0);
			if (count > 0)
			{
				offset += count;
				sent += static_cast<std::size_t>(count);
				continue;
			}
			if (count < 0 && errno != EWOULDBLOCK && errno != EAGAIN)
			{
				MC_LOG_ERROR("dsi", "net: send failed after %u bytes (errno %d)\n", (unsigned)sent, errno);
				return false;
			}
			static long_t s_lastWaitLogMs = 0;
			if (System::currentTimeMillis() - s_lastWaitLogMs > 2000)
			{
				s_lastWaitLogMs = System::currentTimeMillis();
				MC_LOG_INFO("dsi", "net: send waits, %u bytes sent so far, send returned %d errno %d, wifi status %d\n",
					(unsigned)sent, count, errno, Wifi_AssocStatus());
			}
			// The send buffer is full: the radio needs a moment.
			if (System::currentTimeMillis() - startMs > 10000)
				return false;
			waitAFrame();
		}
		return true;
	}

	bool flush() override { return fd >= 0 && !closing; }
	void interruptRead() override {}
	void close() override
	{
		closing = true;
		if (fd >= 0)
			::shutdown(fd, 2);
	}

	std::string getRemoteSocketAddress() const override { return remoteAddress; }
	std::size_t getReceivedByteCount() const override { return received; }
	std::size_t getSentByteCount() const override { return sent; }

private:
	void release()
	{
		closing = true;
		if (fd >= 0)
		{
			::shutdown(fd, 2);
			::closesocket(fd);
		}
		fd = -1;
	}

	int fd = -1;
	bool closing = true;
	std::size_t received = 0, sent = 0;
	std::string remoteAddress;
};

// For the few places that read a reply as a stream (the server list's
// ping): waits for data, a few seconds at most.
class WaitingInputBuffer final : public std::streambuf
{
public:
	explicit WaitingInputBuffer(Socket &value) : socket(value) { setg(buffer, buffer, buffer); }

protected:
	int_type underflow() override
	{
		if (gptr() < egptr())
			return traits_type::to_int_type(*gptr());
		const long_t startMs = System::currentTimeMillis();
		for (;;)
		{
			const int count = socket.read(buffer, sizeof(buffer));
			if (count > 0)
			{
				setg(buffer, buffer, buffer + count);
				return traits_type::to_int_type(*gptr());
			}
			if (count < 0 || System::currentTimeMillis() - startMs > 5000)
				return traits_type::eof();
			waitAFrame();
		}
	}

private:
	Socket &socket;
	char buffer[512];
};

class SocketOutputBuffer final : public std::streambuf
{
public:
	explicit SocketOutputBuffer(Socket &value) : socket(value) { setp(buffer, buffer + sizeof(buffer)); }
	~SocketOutputBuffer() override { sync(); }

protected:
	std::streamsize xsputn(const char *data, std::streamsize length) override
	{
		std::streamsize written = 0;
		while (written < length)
		{
			std::streamsize space = epptr() - pptr();
			if (space == 0)
			{
				if (!flushBuffer())
					return written;
				space = epptr() - pptr();
			}
			const std::streamsize remaining = length - written;
			const std::streamsize count = remaining < space ? remaining : space;
			std::memcpy(pptr(), data + written, static_cast<std::size_t>(count));
			pbump(static_cast<int>(count));
			written += count;
		}
		return written;
	}

	int_type overflow(int_type value) override
	{
		if (traits_type::eq_int_type(value, traits_type::eof()))
			return traits_type::not_eof(value);
		if (!flushBuffer())
			return traits_type::eof();
		*pptr() = traits_type::to_char_type(value);
		pbump(1);
		return value;
	}

	int sync() override { return flushBuffer() && socket.flush() ? 0 : -1; }

private:
	bool flushBuffer()
	{
		const std::streamsize count = pptr() - pbase();
		if (count > 0 && !socket.write(pbase(), static_cast<int>(count)))
			return false;
		pbump(-static_cast<int>(count));
		return true;
	}

	Socket &socket;
	char buffer[1024];
};

template <class Buffer, class Stream>
class OwningStream final : public Stream
{
public:
	explicit OwningStream(Socket &socket) : Stream(nullptr), buffer(socket) { this->rdbuf(&buffer); }

private:
	Buffer buffer;
};

} // namespace

std::unique_ptr<Socket> createSocket() { return std::unique_ptr<Socket>(new DsiSocket()); }

std::unique_ptr<std::istream> createInputStream(Socket &socket)
{
	return std::unique_ptr<std::istream>(new OwningStream<WaitingInputBuffer, std::istream>(socket));
}

std::unique_ptr<std::ostream> createOutputStream(Socket &socket)
{
	return std::unique_ptr<std::ostream>(new OwningStream<SocketOutputBuffer, std::ostream>(socket));
}

// No web on the DS: skins, the resource download and the login server are
// not asked for.
bool readUrl(const std::string &, std::vector<unsigned char> &) { return false; }
int getResponseCode(const std::string &) { return -1; }
bool postUrl(const std::string &, const std::string &, const std::string &, std::vector<unsigned char> &)
{
	return false;
}

} // namespace JavaNetwork

#endif // DSI_PLATFORM
