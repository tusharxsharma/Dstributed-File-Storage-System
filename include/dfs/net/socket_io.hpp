#pragma once

#include <string_view>

// Small POSIX socket helpers shared by the node server and the replica client.
namespace dfs::net {

// Stops writes to a closed peer from raising SIGPIPE on platforms that support
// the per-socket option (macOS/BSD). Linux uses MSG_NOSIGNAL in send_all instead.
void suppress_sigpipe(int socket);

// Sends every byte, retrying short writes and EINTR. Returns false on error or
// when the peer closes the connection.
bool send_all(int socket, std::string_view bytes);

}  // namespace dfs::net
