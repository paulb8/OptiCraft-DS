#include "platform/Log.h"
#include "NetworkManager.h"

#include <chrono>
#include <iostream>
#include <stdexcept>

#ifdef WII_PLATFORM
#include <unistd.h>
#endif
#ifdef DSI_PLATFORM
#include <cstring>
#include <streambuf>
#include "dsi/system/DsiNetwork.h"
#include "platform/PlatformTuning.h"
#endif

#include "NetHandler.h"
#include "Packet.h"
#include "java/JavaNetwork.h"
#include "java/Arithmetic.h"
#include "java/System.h"

int_t NetworkManager::field_28145_d[256];
int_t NetworkManager::field_28144_e[256];
std::atomic<int_t> NetworkManager::numReadThreads{0};
std::atomic<int_t> NetworkManager::numWriteThreads{0};
std::mutex NetworkManager::threadSyncObject;

NetworkManager::NetworkManager(const std::string &host, int_t port, const std::string &s, NetHandler *nethandler)
	: networkSocket(JavaNetwork::createSocket())
	, running(true)
	, serverTerminating(false)
	, terminating(false)
	, terminationReason("")
	, netHandler(nethandler)
	, serverHandler(nethandler != nullptr && nethandler->isServerHandler())
	, chunkDataSendCounter(0)
	, timeSinceLastRead(0)
	, sendQueueByteLength(0)
	, readQueueByteLength(0)
	, field_20100_w(50)
{
	if (networkSocket == nullptr || !networkSocket->connect(host, port))
		throw std::runtime_error("Connection refused: " + host + ":" + std::to_string(port));

	remoteSocketAddress = networkSocket->getRemoteSocketAddress();
	socketInputStream = JavaNetwork::createInputStream(*networkSocket);
	socketOutputStream = JavaNetwork::createOutputStream(*networkSocket);
	if (socketInputStream == nullptr || socketOutputStream == nullptr)
		throw std::runtime_error("Could not create network streams");
	socketOutputStream->exceptions(std::ios::badbit | std::ios::failbit);
#ifdef DSI_PLATFORM
	// No reader or writer thread: see dsiPump().
#elif defined(WII_PLATFORM)
	if (!wiiReadThread.start(&NetworkManager::wiiReadThreadEntry, this, 32 * 1024, 64))
	{
		networkSocket->close();
		throw std::runtime_error("Could not create Wii network read thread");
	}
	if (!wiiWriteThread.start(&NetworkManager::wiiWriteThreadEntry, this, 32 * 1024, 64))
	{
		running = false;
		networkSocket->close();
		wiiReadThread.join();
		throw std::runtime_error("Could not create Wii network write thread");
	}
#else
	try
	{
		readThread = std::thread(&NetworkManager::readThreadRun, this);
		writeThread = std::thread(&NetworkManager::writeThreadRun, this);
	}
	catch (...)
	{
		running = false;
		if (networkSocket != nullptr)
			networkSocket->close();
		wakeThreads();
		if (readThread.joinable())
			readThread.join();
		throw;
	}
#endif
	(void)s;
}

NetworkManager::~NetworkManager()
{
	networkShutdown("disconnect.closed", std::vector<std::string>());
#ifdef WII_PLATFORM
	if (wiiReadThread.joinable() && !wiiReadThread.isCurrent()) wiiReadThread.join();
	if (wiiWriteThread.joinable() && !wiiWriteThread.isCurrent()) wiiWriteThread.join();
#else
	if (closeThread.joinable() && closeThread.get_id() != std::this_thread::get_id())
		closeThread.join();
	if (readThread.joinable() && readThread.get_id() != std::this_thread::get_id())
		readThread.join();
	if (writeThread.joinable() && writeThread.get_id() != std::this_thread::get_id())
		writeThread.join();
#endif
}

void NetworkManager::addToSendQueue(Packet *packet)
{
	std::unique_ptr<Packet> ownedPacket(packet);
	if (ownedPacket == nullptr || serverTerminating || terminating || !running)
		return;

	std::lock_guard<std::mutex> guard(sendQueueLock);
	sendQueueByteLength += ownedPacket->getPacketSize() + 1;
	if (ownedPacket->isChunkDataPacket)
		chunkDataPackets.emplace_back(std::move(ownedPacket));
	else
		dataPackets.emplace_back(std::move(ownedPacket));
	wakeThreads();
}

bool NetworkManager::sendPacket()
{
	bool flag = false;
	try
	{
		if (socketOutputStream == nullptr)
			return false;

		std::unique_ptr<Packet> packet;
		{
			std::lock_guard<std::mutex> guard(sendQueueLock);
			if (!dataPackets.empty() && (chunkDataSendCounter == 0 || JavaArithmetic::longSub(System::currentTimeMillis(), dataPackets[0]->creationTimeMillis) >= chunkDataSendCounter))
			{
				packet = std::move(dataPackets.front());
				dataPackets.pop_front();
				sendQueueByteLength -= packet->getPacketSize() + 1;
			}
		}
		if (packet != nullptr)
		{
			Packet::writePacket(packet.get(), *socketOutputStream);
			if (!socketOutputStream->good())
				throw std::runtime_error("Failed to write network packet");
			field_28144_e[packet->getPacketId()] += packet->getPacketSize() + 1;
			flag = true;
		}

		std::unique_ptr<Packet> packet1;
		{
			std::lock_guard<std::mutex> guard(sendQueueLock);
			if (field_20100_w-- <= 0 && !chunkDataPackets.empty() && (chunkDataSendCounter == 0 || JavaArithmetic::longSub(System::currentTimeMillis(), chunkDataPackets[0]->creationTimeMillis) >= chunkDataSendCounter))
			{
				packet1 = std::move(chunkDataPackets.front());
				chunkDataPackets.pop_front();
				sendQueueByteLength -= packet1->getPacketSize() + 1;
			}
		}
		if (packet1 != nullptr)
		{
			Packet::writePacket(packet1.get(), *socketOutputStream);
			if (!socketOutputStream->good())
				throw std::runtime_error("Failed to write chunk packet");
			field_28144_e[packet1->getPacketId()] += packet1->getPacketSize() + 1;
			field_20100_w = 0;
			flag = true;
		}
	}
	catch (std::exception &exception)
	{
		if (!terminating)
			onNetworkError(exception);
		return false;
	}
	return flag;
}

void NetworkManager::wakeThreads()
{
	threadSleepCondition.notify_all();
}

bool NetworkManager::readPacket()
{
	#ifdef WII_PLATFORM
	constexpr std::size_t MAX_READ_QUEUE_BYTES = 4 * 1024 * 1024;
	constexpr std::size_t MAX_READ_QUEUE_PACKETS = 2048;
	#else
	constexpr std::size_t MAX_READ_QUEUE_BYTES = 32 * 1024 * 1024;
	constexpr std::size_t MAX_READ_QUEUE_PACKETS = 8192;
	#endif
	bool flag = false;
	try
	{
		if (socketInputStream == nullptr)
			return false;

		std::unique_ptr<Packet> packet = Packet::readPacket(*socketInputStream, serverHandler);
		if (packet != nullptr)
		{
			const int_t packetBytesSigned = packet->getPacketSize() + 1;
			if (packetBytesSigned <= 0)
				throw std::runtime_error("Invalid incoming packet size");
			const std::size_t packetBytes = static_cast<std::size_t>(packetBytesSigned);
			field_28145_d[packet->getPacketId()] += packetBytesSigned;
			std::lock_guard<std::mutex> guard(readQueueLock);
			if (readPackets.size() >= MAX_READ_QUEUE_PACKETS ||
			    readQueueByteLength > MAX_READ_QUEUE_BYTES ||
			    packetBytes > MAX_READ_QUEUE_BYTES - readQueueByteLength)
				throw std::runtime_error("Incoming packet queue overflow");
			readQueueByteLength += packetBytes;
			readPackets.emplace_back(std::move(packet));
			flag = true;
		}
		else if (!serverTerminating)
		{
			networkShutdown("disconnect.endOfStream", std::vector<std::string>());
		}
	}
	catch (std::exception &exception)
	{
		if (!terminating)
			onNetworkError(exception);
		return false;
	}
	return flag;
}

void NetworkManager::onNetworkError(std::exception &exception)
{
	MC_LOG_ERROR("game", "%s\n", exception.what());
	networkShutdown("disconnect.genericReason", std::vector<std::string>{std::string("Internal exception: ") + exception.what()});
}

void NetworkManager::networkShutdown(const std::string &s, const std::vector<std::string> &aobj)
{
	std::lock_guard<std::mutex> shutdownGuard(shutdownLock);
	if (!running)
		return;

	MC_LOG_INFO("net", "connection ends: %s%s%s\n", s.c_str(), aobj.empty() ? "" : " ", aobj.empty() ? "" : aobj[0].c_str());
	terminationReason = s;
	field_20101_t = aobj;
	terminating = true;
	running = false;
	wakeThreads();

	// Only close the socket here so a blocked recv() in the read thread returns
	// and both threads observe running == false and exit. Do NOT free the stream
	// or socket objects: another thread may still be inside is.get()/flush().
	// They are released in the destructor, after both threads have been joined.
	if (networkSocket != nullptr)
		networkSocket->close();
}

#ifdef DSI_PLATFORM
namespace
{
// A stream over bytes already received, which remembers running out of them.
class ReceivedBytes final : public std::streambuf
{
public:
	ReceivedBytes(char *data, std::size_t length) { setg(data, data, data + length); }
	bool starved = false;
	std::size_t consumed() const { return static_cast<std::size_t>(gptr() - eback()); }

protected:
	int_type underflow() override
	{
		starved = true;
		return traits_type::eof();
	}
};
}

// Reads packets out of dsiRx while whole ones are there. False after an error
// that has shut the connection down.
bool NetworkManager::dsiParsePackets()
{
	const long_t startMs = System::currentTimeMillis();
	// A packet that was not all there is tried again once a fair piece more of
	// it has come, or a tenth of a second has passed: its last few bytes may be
	// all that was missing, with nothing behind them for a while.
	if (dsiRxRetryAt != 0 && startMs - dsiRxRetryMs >= 100)
		dsiRxRetryAt = 0;
	while (dsiRx.size() > dsiRxHead && dsiRx.size() - dsiRxHead >= dsiRxRetryAt)
	{
		const std::size_t available = dsiRx.size() - dsiRxHead;
		ReceivedBytes bytes(dsiRx.data() + dsiRxHead, available);
		std::istream stream(&bytes);
		std::unique_ptr<Packet> packet;
		bool failed = false;
		std::string failure;
		try
		{
			packet = Packet::readPacket(stream, serverHandler);
		}
		catch (std::exception &exception)
		{
			failed = true;
			failure = exception.what();
		}
		catch (...)
		{
			failed = true;
			failure = "unknown error reading a packet";
		}
		if (bytes.starved)
		{
			// The rest of this packet is still on its way. A big one (a chunk)
			// arrives over many ticks: not worth reading from the start again
			// until a fair piece more of it is here.
			dsiRxRetryAt = available + (available >= 2048 ? 1024 : 1);
			dsiRxRetryMs = startMs;
			break;
		}
		if (failed || packet == nullptr)
		{
			std::runtime_error exception(failed ? failure : "Bad packet");
			onNetworkError(exception);
			return false;
		}
		dsiRxHead += bytes.consumed();
		dsiRxRetryAt = 0;
		const int_t packetBytes = packet->getPacketSize() + 1;
		field_28145_d[packet->getPacketId()] += packetBytes;
		readQueueByteLength += static_cast<std::size_t>(packetBytes > 0 ? packetBytes : 0);
		readPackets.emplace_back(std::move(packet));
		// Reading a chunk packet inflates it: a few a tick is all a frame has
		// time for. The rest waits in dsiRx.
		if (System::currentTimeMillis() - startMs >= PLATFORM_DSI_NET_PARSE_BUDGET_MS)
			break;
	}
	if (dsiRxHead == dsiRx.size())
	{
		dsiRx.clear();
		dsiRxHead = 0;
	}
	else if (dsiRxHead >= 4096)
	{
		dsiRx.erase(dsiRx.begin(), dsiRx.begin() + static_cast<std::ptrdiff_t>(dsiRxHead));
		dsiRxHead = 0;
	}
	return true;
}

void NetworkManager::dsiPump()
{
	dsiNetworkYield();
	if (!running)
		return;
#ifdef DSI_NET_TRACE
	static int s_calls = 0;
	if (++s_calls % 100 == 0)
		MC_LOG_INFO("net", "pump %d: sent %u received %u queued %u+%u rx %u, %s\n", s_calls,
			(unsigned)networkSocket->getSentByteCount(), (unsigned)networkSocket->getReceivedByteCount(),
			(unsigned)dataPackets.size(), (unsigned)chunkDataPackets.size(), (unsigned)(dsiRx.size() - dsiRxHead),
			dsiWifiStatusText().c_str());
#endif

	while (running && sendPacket())
	{
	}
	try
	{
		if (running && socketOutputStream != nullptr)
			socketOutputStream->flush();
	}
	catch (std::exception &exception)
	{
		if (!terminating)
			onNetworkError(exception);
		return;
	}
	if (serverTerminating)
	{
		// The goodbye has been sent (closeConnection()).
		if (running)
			networkShutdown("disconnect.closed", std::vector<std::string>());
		return;
	}

	// Take what has arrived, unless more is waiting to be read out than the
	// game is getting through: the server then waits its turn (TCP's own flow
	// control) instead of this buffer growing.
	bool closed = false;
	std::size_t taken = 0;
	while (running && dsiRx.size() - dsiRxHead < PLATFORM_DSI_NET_RX_BYTES && taken < 16384)
	{
		const std::size_t before = dsiRx.size();
		dsiRx.resize(before + 2048);
		const int count = networkSocket->read(dsiRx.data() + before, 2048);
		dsiRx.resize(before + (count > 0 ? static_cast<std::size_t>(count) : 0));
		if (count < 0)
			closed = true;
		if (count <= 0)
			break;
		taken += static_cast<std::size_t>(count);
	}
	if (!dsiParsePackets())
		return;
	if (closed && running)
		networkShutdown("disconnect.endOfStream", std::vector<std::string>());
}
#endif

void NetworkManager::processReadPackets()
{
#ifdef DSI_PLATFORM
	dsiPump();
#endif
	bool sendQueueOverflow;
	{
		std::lock_guard<std::mutex> guard(sendQueueLock);
		sendQueueOverflow = sendQueueByteLength > 0x100000;
	}
	if (sendQueueOverflow)
		networkShutdown("disconnect.overflow", std::vector<std::string>());

	bool empty;
	{
		std::lock_guard<std::mutex> guard(readQueueLock);
		empty = readPackets.empty();
	}

	if (empty)
	{
		if (timeSinceLastRead++ == 1200)
			networkShutdown("disconnect.timeout", std::vector<std::string>());
	}
	else
	{
		timeSinceLastRead = 0;
	}

	for (int_t i = 1000; i-- >= 0;)
	{
		std::unique_ptr<Packet> packet;
		{
			std::lock_guard<std::mutex> guard(readQueueLock);
			if (readPackets.empty())
				break;
			packet = std::move(readPackets.front());
			readPackets.pop_front();
			const int_t packetBytes = packet != nullptr ? packet->getPacketSize() + 1 : 0;
			if (packetBytes > 0 && static_cast<std::size_t>(packetBytes) <= readQueueByteLength)
				readQueueByteLength -= static_cast<std::size_t>(packetBytes);
			else if (packetBytes > 0)
				readQueueByteLength = 0;
		}
		if (packet != nullptr && netHandler != nullptr)
		{
			try
			{
				packet->processPacket(*netHandler);
			}
			catch (std::exception &exception)
			{
				onNetworkError(exception);
				std::lock_guard<std::mutex> guard(readQueueLock);
				readPackets.clear();
				readQueueByteLength = 0;
				break;
			}
			catch (...)
			{
				std::runtime_error exception("Unhandled exception while processing network packet");
				onNetworkError(exception);
				std::lock_guard<std::mutex> guard(readQueueLock);
				readPackets.clear();
				readQueueByteLength = 0;
				break;
			}
		}
	}

	wakeThreads();

	{
		std::lock_guard<std::mutex> guard(readQueueLock);
		empty = readPackets.empty();
	}
	if (terminating && empty && netHandler != nullptr)
		netHandler->handleErrorMessage(terminationReason, field_20101_t);
}

std::size_t NetworkManager::getReadQueuePacketCount()
{
	std::lock_guard<std::mutex> guard(readQueueLock);
	return readPackets.size();
}

std::size_t NetworkManager::getReadQueueByteLength()
{
	std::lock_guard<std::mutex> guard(readQueueLock);
	return readQueueByteLength;
}

std::size_t NetworkManager::getSocketReceivedByteCount() const
{
	return networkSocket != nullptr ? networkSocket->getReceivedByteCount() : 0;
}

std::size_t NetworkManager::getSocketSentByteCount() const
{
	return networkSocket != nullptr ? networkSocket->getSentByteCount() : 0;
}

bool NetworkManager::isReadThreadActive() const
{
	return numReadThreads.load(std::memory_order_relaxed) > 0;
}

bool NetworkManager::isWriteThreadActive() const
{
	return numWriteThreads.load(std::memory_order_relaxed) > 0;
}

void NetworkManager::closeConnection()
{
	wakeThreads();
	serverTerminating = true;
	if (networkSocket != nullptr)
		networkSocket->interruptRead();

#ifdef DSI_PLATFORM
	// What is queued (the disconnect packet) goes out now, and with it the
	// connection: there may be no further tick to do it in.
	dsiPump();
#elif defined(WII_PLATFORM)
	// The writer closes the connection after the queued disconnect packet has
	// been flushed. interruptRead() only shuts down the receive side on Wii.
#else
	// Java can detach this helper safely because the NetworkManager remains GC-reachable.
	// In C++, keep the delayed closer owned by the manager so it cannot outlive `this`.
	if (!closeThread.joinable())
	{
		closeThread = std::thread([this]()
		{
			std::unique_lock<std::mutex> lock(threadSleepLock);
			threadSleepCondition.wait_for(lock, std::chrono::milliseconds(2000), [this]()
			{
				return !running.load();
			});
			lock.unlock();
			if (running.load())
				networkShutdown("disconnect.closed", std::vector<std::string>());
		});
	}
#endif
}

#ifdef WII_PLATFORM
void *NetworkManager::wiiReadThreadEntry(void *argument)
{
	try { static_cast<NetworkManager *>(argument)->readThreadRun(); }
	catch (...) { /* Never unwind a C++ exception through the LWP C entry point. */ }
	return nullptr;
}

void *NetworkManager::wiiWriteThreadEntry(void *argument)
{
	try { static_cast<NetworkManager *>(argument)->writeThreadRun(); }
	catch (...) { /* Never unwind a C++ exception through the LWP C entry point. */ }
	return nullptr;
}
#endif

void NetworkManager::readThreadRun()
{
	numReadThreads++;
	try
	{
		while (running && !serverTerminating)
		{
			while (running && !serverTerminating && readPacket())
			{
			}
			sleepThread();
		}
	}
	catch (...)
	{
		numReadThreads--;
		throw;
	}
	numReadThreads--;
}

void NetworkManager::writeThreadRun()
{
	numWriteThreads++;
	try
	{
		while (running)
		{
			while (running && sendPacket())
			{
			}
			try
			{
				if (socketOutputStream != nullptr)
					socketOutputStream->flush();
			}
			catch (std::exception &exception)
			{
				if (!terminating)
					onNetworkError(exception);
				MC_LOG_ERROR("game", "%s\n", exception.what());
			}
			sleepThread();

			if (serverTerminating && running)
			{
				bool queueEmpty;
				{
					std::lock_guard<std::mutex> guard(sendQueueLock);
					queueEmpty = dataPackets.empty() && chunkDataPackets.empty();
				}
				if (queueEmpty)
					networkShutdown("disconnect.closed", std::vector<std::string>());
			}
		}
	}
	catch (...)
	{
		numWriteThreads--;
		throw;
	}
	numWriteThreads--;
}

void NetworkManager::sleepThread()
{
#ifdef WII_PLATFORM
	// A bounded sleep keeps shutdown latency low. The desktop condition variable
	// is intentionally avoided: its wait backend is not implemented by the Wii
	// libstdc++ build, for the same reason std::thread throws ENOSYS.
	usleep(2000);
#else
	std::unique_lock<std::mutex> lock(threadSleepLock);
	threadSleepCondition.wait_for(lock, std::chrono::milliseconds(2));
#endif
}

bool NetworkManager::isRunning(NetworkManager *networkmanager)
{
	return networkmanager != nullptr && networkmanager->running;
}

bool NetworkManager::isServerTerminating(NetworkManager *networkmanager)
{
	return networkmanager != nullptr && networkmanager->serverTerminating;
}

bool NetworkManager::readNetworkPacket(NetworkManager *networkmanager)
{
	return networkmanager != nullptr && networkmanager->readPacket();
}

bool NetworkManager::sendNetworkPacket(NetworkManager *networkmanager)
{
	return networkmanager != nullptr && networkmanager->sendPacket();
}

bool NetworkManager::isTerminating(NetworkManager *networkmanager)
{
	return networkmanager != nullptr && networkmanager->terminating;
}

void NetworkManager::handleNetworkException(NetworkManager *networkmanager, std::exception &exception)
{
	if (networkmanager != nullptr)
		networkmanager->onNetworkError(exception);
}

std::thread *NetworkManager::getReadThread(NetworkManager *networkmanager)
{
	return networkmanager != nullptr ? &networkmanager->readThread : nullptr;
}

std::thread *NetworkManager::getWriteThread(NetworkManager *networkmanager)
{
	return networkmanager != nullptr ? &networkmanager->writeThread : nullptr;
}

std::ostream *NetworkManager::getSocketOutputStream(NetworkManager *networkmanager)
{
	return networkmanager != nullptr ? networkmanager->socketOutputStream.get() : nullptr;
}
