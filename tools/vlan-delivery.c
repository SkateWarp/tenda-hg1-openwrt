/* SPDX-License-Identifier: GPL-2.0-only */
/* Count VLAN appearances on a Linux Ethernet netdevice. No frame data or
 * link addresses are copied into userspace. This never joins promiscuous mode. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_VIDS 8
struct filter {
	struct sock_filter ins[64];
	unsigned int len;
};
struct tally {
	uint64_t packets, bytes, aux_outer;
};

static void stmt(struct filter *f, unsigned short code, unsigned int k)
{
	f->ins[f->len++] = (struct sock_filter)BPF_STMT(code, k);
}
static void equal(struct filter *f, unsigned int k, unsigned char yes, unsigned char no)
{
	f->ins[f->len++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, k, yes, no);
}

/* Stop at an untagged header. The return value is a class marker, not data. */
static void require_tag(struct filter *f, unsigned int offset, unsigned int otherwise)
{
	stmt(f, BPF_LD | BPF_H | BPF_ABS, offset);
	equal(f, ETH_P_8021Q, 3, 0);
	equal(f, ETH_P_8021AD, 2, 0);
	equal(f, 0x9100, 1, 0);
	stmt(f, BPF_RET | BPF_K, otherwise);
}

static int observer(unsigned int ifindex, int inner, const int *vid, int n)
{
	struct filter f = {0};
	struct sockaddr_ll addr = {.sll_family = AF_PACKET, .sll_ifindex = ifindex,
		.sll_protocol = htons(ETH_P_ALL)};
	int aux = 1, size = 32768;
	int fd = socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;

	stmt(&f, BPF_LD | BPF_W | BPF_ABS, SKF_AD_OFF + SKF_AD_VLAN_TAG_PRESENT);
	unsigned int metadata = f.len;
	equal(&f, 0, 0, 0);
	require_tag(&f, 12, inner ? 0 : n + 1);
	if (inner) require_tag(&f, 16, 0);
	stmt(&f, BPF_LD | BPF_H | BPF_ABS, inner ? 18 : 14);
	unsigned int choose = f.len;
	stmt(&f, BPF_JMP | BPF_JA, 0);

	f.ins[metadata].jf = f.len - metadata - 1;
	if (inner) {
		require_tag(&f, 12, 0);
		stmt(&f, BPF_LD | BPF_H | BPF_ABS, 14);
	} else {
		stmt(&f, BPF_LD | BPF_W | BPF_ABS, SKF_AD_OFF + SKF_AD_VLAN_TAG);
	}
	f.ins[choose].k = f.len - choose - 1;
	stmt(&f, BPF_ALU | BPF_AND | BPF_K, 0xfff);
	for (int i = 0; i < n; i++) {
		equal(&f, vid[i], 0, 1);
		stmt(&f, BPF_RET | BPF_K, i + 1);
	}
	stmt(&f, BPF_RET | BPF_K, 0);
	struct sock_fprog program = {.len = f.len, .filter = f.ins};
	if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &program, sizeof(program)) < 0 ||
	    setsockopt(fd, SOL_PACKET, PACKET_AUXDATA, &aux, sizeof(aux)) < 0 ||
	    bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		int saved = errno;
		close(fd); errno = saved; return -1;
	}
	return fd;
}

static int sample(int fd, int n, int inner, struct tally count[MAX_VIDS + 1][2])
{
	for (int i = 0; i < 64; i++) {
		struct sockaddr_ll addr = {0};
		union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(struct tpacket_auxdata))]; } control;
		struct msghdr msg = {.msg_name = &addr,
			.msg_namelen = offsetof(struct sockaddr_ll, sll_halen),
			.msg_control = control.data, .msg_controllen = sizeof(control.data)};
		/* No iovec: only the kernel-filtered snapshot length and ancillary
		 * metadata are returned. The address buffer ends before sll_addr. */
		ssize_t mark = recvmsg(fd, &msg, MSG_TRUNC | MSG_DONTWAIT);
		if (mark < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
		if (mark < 1 || mark > n + !inner || addr.sll_hatype != ARPHRD_ETHER ||
		    (msg.msg_flags & MSG_CTRUNC)) { errno = EPROTO; return -1; }
		struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
		if (!c || c->cmsg_level != SOL_PACKET || c->cmsg_type != PACKET_AUXDATA ||
		    c->cmsg_len < CMSG_LEN(sizeof(struct tpacket_auxdata))) { errno = EPROTO; return -1; }
		struct tpacket_auxdata aux;
		memcpy(&aux, CMSG_DATA(c), sizeof(aux));
		struct tally *t = &count[mark - 1][addr.sll_pkttype == PACKET_OUTGOING];
		t->packets++;
		t->bytes += aux.tp_len;
		t->aux_outer += !!(aux.tp_status & TP_STATUS_VLAN_VALID);
	}
	return 0;
}

static int64_t now_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts)) { perror("clock"); exit(1); }
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int number(const char *s, int max)
{
	char *end;
	if (*s < '0' || *s > '9') return -1;
	long value = strtol(s, &end, 10);
	return *end || value < 0 || value > max ? -1 : (int)value;
}

int main(int argc, char **argv)
{
	int vid[MAX_VIDS], n = argc - 3;
	if (n < 1 || n > MAX_VIDS || strlen(argv[1]) >= IFNAMSIZ) goto usage;
	int seconds = number(argv[2], 60);
	if (seconds < 1) goto usage;
	for (int i = 0; i < n; i++) {
		vid[i] = number(argv[i + 3], 4094);
		if (vid[i] < 0) goto usage;
		for (int j = 0; j < i; j++) if (vid[i] == vid[j]) goto usage;
	}
	unsigned int index = if_nametoindex(argv[1]);
	if (!index) { perror("if_nametoindex"); return 1; }
	struct pollfd fds[2];
	struct tally counts[2][MAX_VIDS + 1][2] = {0};
	int complete = 1;
	for (int i = 0; i < 2; i++) {
		fds[i] = (struct pollfd){.fd = observer(index, i, vid, n), .events = POLLIN};
		if (fds[i].fd < 0) { perror("VLAN observer socket"); return 1; }
	}
	struct sockaddr_ll bound = {0};
	socklen_t addrlen = offsetof(struct sockaddr_ll, sll_halen);
	if (getsockname(fds[0].fd, (struct sockaddr *)&bound, &addrlen) < 0 ||
	    bound.sll_hatype != ARPHRD_ETHER) {
		fputs("Measurement requires an Ethernet netdevice\n", stderr); return 1;
	}
	int64_t start = now_ms(), deadline = start + 1000 * seconds;
	printf("ready=1 interface=%s ifindex=%u seconds=%d\n", argv[1], index, seconds);
	fflush(stdout);
	for (;;) {
		int64_t left = deadline - now_ms();
		if (left <= 0) break;
		if (poll(fds, 2, (int)left) < 0) {
			if (errno == EINTR) continue;
			perror("poll"); return 1;
		}
		for (int i = 0; i < 2; i++) {
			if (fds[i].revents & (POLLHUP | POLLNVAL | POLLERR)) { complete = 0; break; }
			if ((fds[i].revents & POLLIN) && sample(fds[i].fd, n, i, counts[i]) < 0) {
				perror("recvmsg"); return 1;
			}
		}
		if (!complete) break;
	}
	/* Relate sampled counts to every filter hit, including socket drops
	 * and any packet queued at the end of the poll window. */
	for (int layer = 0; layer < 2; layer++) {
		struct tpacket_stats stat;
		socklen_t len = sizeof(stat);
		uint64_t sampled = 0;
		for (int i = 0; i < n + !layer; i++) {
			struct tally *x = counts[layer][i];
			sampled += x[0].packets + x[1].packets;
			printf("position=%s vid=%d rx_frames=%" PRIu64 " tx_frames=%" PRIu64
			       " rx_skb_bytes=%" PRIu64 " tx_skb_bytes=%" PRIu64
			       " rx_aux_outer=%" PRIu64 " tx_aux_outer=%" PRIu64 "\n",
			       i == n ? "untagged" : layer ? "inner" : "outer",
			       i == n ? -1 : vid[i], x[0].packets, x[1].packets,
			       x[0].bytes, x[1].bytes, x[0].aux_outer, x[1].aux_outer);
		}
		if (getsockopt(fds[layer].fd, SOL_PACKET, PACKET_STATISTICS, &stat, &len) < 0) {
			perror("packet statistics"); return 1;
		}
		printf("socket=%s matched=%u sampled=%" PRIu64 " socket_drops=%u\n",
		       layer ? "inner" : "outer", stat.tp_packets, sampled, stat.tp_drops);
		if (stat.tp_drops || stat.tp_packets != sampled) complete = 0;
		close(fds[layer].fd);
	}
	if (if_nametoindex(argv[1]) != index) complete = 0;
	printf("observer=%s elapsed_ms=%" PRId64 "\n", complete ? "complete" : "partial", now_ms()-start);
	return !complete;
usage:
	fputs("usage: vlan-delivery ETHERNET_INTERFACE SECONDS(1..60) VID [VID ...] (max 8)\n", stderr);
	return 2;
}
