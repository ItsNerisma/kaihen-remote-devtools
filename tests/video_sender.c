#include "video_sender.h"

#include <assert.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"

uint64_t platformNowMs(void) {
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

bool platformExitRequested(void) {
    return false;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    alarm(8);
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    Connection connection = {.fd = pair[0]};
    VideoSender* sender = startSender(&connection);
    assert(sender);
    char first[] = "first";
    assert(submitPacket(sender, first, 5));
    assert(submitPacket(sender, "second", 6));
    // Once the second packet is accepted the first buffer is ours again.
    memcpy(first, "third", 5);
    assert(submitPacket(sender, first, 5));
    assert(finishSender(sender));
    char received[16];
    assert(recv(pair[1], received, sizeof(received), MSG_WAITALL) == sizeof(received));
    assert(memcmp(received, "firstsecondthird", sizeof(received)) == 0);

    // A connected peer that stops reading must not hang the producer or accept another delta.
    const int limit = 4096;
    assert(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &limit, sizeof(limit)) == 0);
    static const char large[1024 * 1024];
    sender = startSender(&connection);
    assert(sender);
    assert(submitPacket(sender, large, sizeof(large)));
    assert(!submitPacket(sender, "late", 4));
    assert(!finishSender(sender));
    close(pair[1]);
    close(pair[0]);
    return 0;
}
