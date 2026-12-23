/*
 * hi3861-reboot -- ask the Hi3861L Wi-Fi MCU to reset the T31.
 *
 * ANRAN C2 (Ingenic T31ZL + Hi3861L), stock 3.10.14-Archon kernel.
 * Full explanation: README.md next to this file.
 *
 * WHY
 *   A plain reboot(2) of the T31 leaves the SDIO link to the Hi3861L dead on
 *   the next boot: the card enumerates and hcc_host_init succeeds, but the
 *   Hi3861L never answers again (no replies, frozen SDIO IRQ count). It stays
 *   that way until the Hi3861L's 180 s inactivity rule resets the T31.
 *   The stock firmware never reboots the T31 directly: on SIGTERM, ppsapp
 *   sends the Hi3861L a "reboot" request and the Hi3861L resets the T31,
 *   which brings both sides back in step. This tool sends that same request.
 *
 * WHAT IT SENDS
 *   Two user messages through the kernel's Hichannel netlink pass-through
 *   (protocol 28), 16 bytes each. First the disconnect (command 0x09):
 *     55 01 a7 00 00 00 08 00 | 55 11 09 00 00 00 08 00
 *   While the chip runs its softAP (Thingino's setup portal) it ignores the
 *   reboot request; the disconnect stops the AP and puts the chip in station
 *   mode, where the reboot request works (tested 2026-12-23). In station mode
 *   it only drops the link a moment before the reset. Then the reboot request:
 *     outer header  55 01 <id> 00 00 00 08 00
 *                   magic, type 1 (command), request id, 0, seq 0, length 8
 *     inner header  55 <csum> 00 00 00 00 08 00
 *                   magic, checksum, command 0x00 (reboot), 0, 0, 0, length 8
 *   The inner checksum is the low byte of the sum of inner bytes 2..len-1
 *   (here 0x00 + 0x08 = 0x08). The Hi3861L does not enforce it, but we match
 *   the stock bytes exactly.
 *   Never extend this tool to send command 0x68 (shutdown) or 0x03
 *   (standby): those ask the Hi3861L to cut the T31's power.
 *
 * HOW IT IS USED
 *   As the last ::shutdown action in /etc/inittab, after "umount -a -r".
 *   BusyBox init runs shutdown actions before it kills processes, so the
 *   filesystems are already read-only and the request goes out while the
 *   system is otherwise intact. The Hi3861L resets the T31 within a second.
 *   If no reset arrives within the timeout, the tool exits 1 and init goes
 *   on with its normal reboot(2) (the link will then be dead until the
 *   180 s rule recovers it).
 *
 * usage: hi3861-reboot [-t seconds] [-T]
 *   -t N   seconds to wait for the reset before giving up (default 5)
 *   -T     self-test the message bytes and exit (runs on the build host)
 *
 * Exit: does not return on success (the T31 is reset); 1 on failure.
 *
 * Build: see Makefile (static, any mipsel uClibc toolchain).
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#define NL_PROTO_HICHANNEL  28      /* Hichannel user-message pass-through */
#define MAGIC               0x55
#define TYPE_COMMAND        1
#define CMD_REBOOT          0x00    /* ppsapp: "send reboot cmd" */
#define CMD_DISCONNECT      0x09    /* ppsapp FUN_00444404; also stops the softAP */
#define DISCONNECT_ID       0xa7
#define REQUEST_ID          0xa6    /* first command id stock uses */
#define HDR_LEN             8
#define MSG_LEN             (2 * HDR_LEN)

/* Stock bytes, from ppsapp's reboot sender (VA 0x441d18) and framer (0x44161c). */
static const uint8_t expected_msg[MSG_LEN] = {
    0x55, 0x01, 0xa6, 0x00, 0x00, 0x00, 0x08, 0x00,
    0x55, 0x08, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
};

/* Inner checksum: low byte of the sum of inner bytes 2 .. len-1. */
static uint8_t inner_checksum(const uint8_t *inner, size_t len)
{
    unsigned sum = 0;
    for (size_t i = 2; i < len; i++)
        sum += inner[i];
    return (uint8_t)sum;
}

static const uint8_t expected_disconnect[MSG_LEN] = {
    0x55, 0x01, 0xa7, 0x00, 0x00, 0x00, 0x08, 0x00,
    0x55, 0x11, 0x09, 0x00, 0x00, 0x00, 0x08, 0x00,
};

/* A command with no data: outer type 1, request id, inner command byte. */
static void build_msg(uint8_t m[MSG_LEN], uint8_t id, uint8_t cmd)
{
    memset(m, 0, MSG_LEN);
    m[0] = MAGIC;
    m[1] = TYPE_COMMAND;
    m[2] = id;
    m[6] = HDR_LEN;                 /* outer length: bytes after the outer header */

    uint8_t *in = m + HDR_LEN;
    in[0] = MAGIC;
    in[2] = cmd;
    in[6] = HDR_LEN;                /* inner length: includes the inner header */
    in[1] = inner_checksum(in, HDR_LEN);
}

static int self_test(void)
{
    uint8_t m[MSG_LEN];
    int bad = 0;

    build_msg(m, DISCONNECT_ID, CMD_DISCONNECT);
    int ok = memcmp(m, expected_disconnect, MSG_LEN) == 0;
    bad |= !ok;
    printf("disconnect message: ");
    for (int i = 0; i < MSG_LEN; i++)
        printf("%02x", m[i]);
    printf(" %s\n", ok ? "OK" : "MISMATCH");

    build_msg(m, REQUEST_ID, CMD_REBOOT);
    ok = memcmp(m, expected_msg, MSG_LEN) == 0;
    bad |= !ok;
    printf("reboot message:     ");
    for (int i = 0; i < MSG_LEN; i++)
        printf("%02x", m[i]);
    printf(" %s\n", ok ? "OK" : "MISMATCH");
    return bad;
}

static int send_request(uint8_t id, uint8_t cmd)
{
    int fd = socket(AF_NETLINK, SOCK_RAW, NL_PROTO_HICHANNEL);
    if (fd < 0) {
        fprintf(stderr, "hi3861-reboot: netlink socket: %s\n", strerror(errno));
        return -1;
    }

    /* Let the kernel pick our port id so we never clash with hi3861d (1100).
     * The driver sends device messages to the port of the last sender; that
     * only matters for the second before the reset, and hi3861d reclaims it
     * with its next heartbeat if the reset never comes. */
    struct sockaddr_nl local = { .nl_family = AF_NETLINK };
    socklen_t alen = sizeof local;
    if (bind(fd, (struct sockaddr *)&local, sizeof local) < 0 ||
        getsockname(fd, (struct sockaddr *)&local, &alen) < 0) {
        fprintf(stderr, "hi3861-reboot: netlink bind: %s\n", strerror(errno));
        close(fd);
        return -1;
    }

    uint8_t buf[NLMSG_SPACE(MSG_LEN)];
    memset(buf, 0, sizeof buf);
    struct nlmsghdr *nh = (struct nlmsghdr *)buf;
    nh->nlmsg_len = NLMSG_LENGTH(MSG_LEN);
    nh->nlmsg_pid = local.nl_pid;
    build_msg(NLMSG_DATA(nh), id, cmd);

    struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };   /* nl_pid 0 = kernel */
    if (sendto(fd, buf, nh->nlmsg_len, 0, (struct sockaddr *)&kernel, sizeof kernel) < 0) {
        fprintf(stderr, "hi3861-reboot: send: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    int timeout_s = 5;
    int opt;

    while ((opt = getopt(argc, argv, "t:Th")) != -1) {
        switch (opt) {
        case 't': timeout_s = atoi(optarg); break;
        case 'T': return self_test();
        default:
            fprintf(stderr, "usage: %s [-t seconds] [-T]\n", argv[0]);
            return 2;
        }
    }

    sync();
    /* A failed disconnect is no reason to skip the reboot request. */
    if (send_request(DISCONNECT_ID, CMD_DISCONNECT) == 0)
        usleep(300 * 1000);     /* the chip ACKs it in about 40 ms */
    if (send_request(REQUEST_ID, CMD_REBOOT) != 0)
        return 1;
    fprintf(stderr, "hi3861-reboot: reboot request sent to Hi3861L\n");

    /* The Hi3861L resets the T31 within about a second; we never get past
     * this sleep when it works. */
    sleep(timeout_s > 0 ? (unsigned)timeout_s : 1);

    fprintf(stderr, "hi3861-reboot: no reset after %d s; falling back to a plain reboot "
                    "(Wi-Fi will be dead until the Hi3861L's 180 s reset)\n", timeout_s);
    return 1;
}
