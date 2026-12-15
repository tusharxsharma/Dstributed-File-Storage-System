#include "dfs/net/socket_io.hpp"

#include <cerrno>
#include <cstddef>
#include <sys/socket.h>

namespace dfs::net {
namespace {
int send_flags() {
#ifdef MSG_NOSIGNAL
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}
}  // namespace

void suppress_sigpipe(int socket) {
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    (void)::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#else
    (void)socket;
#endif
}

bool send_all(int socket, std::string_view bytes) {
    std::size_t offset = 0U;
    while (offset < bytes.size()) {
        const auto count = ::send(socket, bytes.data() + offset, bytes.size() - offset, send_flags());
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

}  // namespace dfs::net
