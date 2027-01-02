#!/usr/bin/env python3
"""Connect with the production CtrConnector while connect() answers like the 3DS."""
from pathlib import Path
import subprocess
import tempfile

from dependency_paths import dependency

code = r'''
#include <asio.hpp>
#include <cassert>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "platform/ctr/connect.hpp"

int pending, calls, plainCalls, hardError;
extern "C" int connect(int fd, const sockaddr *address, socklen_t size)
{
	if ((fcntl(fd, F_GETFL) & O_NONBLOCK) == 0) plainCalls++;
	else if (hardError != 0) { errno = hardError; return -1; }
	else if (calls++ < pending) { errno = calls == 1 ? EINPROGRESS : EALREADY; return -1; }
	return static_cast<int>(syscall(SYS_connect, fd, address, size));
}

asio::error_code Run(asio::io_context &ioc, asio::ip::tcp::socket &socket, const asio::ip::tcp::endpoint &endpoint, int pendingCalls)
{
	pending = pendingCalls; calls = plainCalls = 0;
	uint32_t now = 0xFFFFFF00; // the clock may wrap around
	devilution::CtrConnector connector(socket, endpoint, now);
	asio::error_code error;
	for (int i = 0; i < 4000; i++, now += 5) {
		if (connector.Poll(now, error)) return error;
		ioc.restart(); ioc.poll();
	}
	assert(false);
}

int main()
{
	asio::io_context ioc;
	asio::ip::tcp::acceptor listener(ioc, { asio::ip::address_v4::loopback(), 0 });
	const auto endpoint = listener.local_endpoint();
	// At once, after 3 seconds still connecting, after retrying from new sockets, and when it has to be a plain connect.
	for (int pendingCalls : { 0, 60, 250, -1 }) {
		hardError = pendingCalls < 0 ? EINVAL : 0;
		asio::ip::tcp::socket socket(ioc), peer(ioc);
		assert(!Run(ioc, socket, endpoint, pendingCalls));
		assert(plainCalls == (pendingCalls < 0 ? 1 : 0));
		listener.accept(peer);
		// Asynchronous operations still work afterwards.
		char received = 0; bool done = false;
		asio::async_read(socket, asio::buffer(&received, 1), [&](asio::error_code error, size_t) { assert(!error); done = true; });
		ioc.restart(); ioc.poll(); assert(!done);
		asio::write(peer, asio::buffer("A", 1));
		ioc.restart(); ioc.run(); assert(done && received == 'A');
	}
	listener.close(); hardError = 0;
	asio::ip::tcp::socket socket(ioc);
	assert(Run(ioc, socket, endpoint, 0) == asio::error::connection_refused);
	assert(plainCalls == 0);
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp, binary = Path(directory) / 'test.cpp', Path(directory) / 'test'
    cpp.write_text(code)
    subprocess.run(['c++', '-std=c++23', '-pthread', '-fsanitize=address,undefined', '-ISource',
                    '-I' + str(dependency('asio') / 'asio/include'), str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=20)
print('PASS: connections still in progress are not taken for failures')
