/* SPDX-License-Identifier: GPL-2.0-only */
/* Isolated lab generator. Both synthetic endpoints use 96-byte frames. */
#include <arpa/inet.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void word(uint8_t *p, unsigned int n)
{
	p[0] = n >> 8; p[1] = n;
}

static int send_set(const char *device, int reverse)
{
	const unsigned char addresses[2][6] = {{2,0,0,0,0,1},{2,0,0,0,0,2}};
	const struct test {int n[2], outer, inner;} cases[] = {
		{{7,2},69,-1}, {{3,5},200,-1}, {{2,4},400,300},
		{{2,3},-1,-1}, {{11,9},333,-1}
	};
	unsigned int index = if_nametoindex(device);
	struct sockaddr_ll dest = {.sll_family=AF_PACKET,.sll_protocol=htons(ETH_P_ALL),.sll_ifindex=index,.sll_halen=6};
	int fd = socket(AF_PACKET,SOCK_RAW,htons(ETH_P_ALL));
	if (!index || fd < 0) return -1;
	memcpy(dest.sll_addr,addresses[reverse],6);
	for (unsigned int i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
		unsigned char frame[96] = {0};
		const struct test *t = &cases[i];
		memcpy(frame,addresses[reverse],6); memcpy(frame+6,addresses[!reverse],6);
		int off = 12;
		if (t->outer >= 0) {
			word(frame+off,t->inner >= 0 ? 0x88a8 : 0x8100); word(frame+off+2,t->outer); off+=4;
		}
		if (t->inner >= 0) {word(frame+off,0x8100); word(frame+off+2,t->inner); off+=4;}
		word(frame+off,0x88b5);
		for (int j=0;j<t->n[reverse];j++) {
			if (sendto(fd,frame,sizeof(frame),0,(struct sockaddr *)&dest,sizeof(dest)) != sizeof(frame)) return -1;
		}
	}
	return close(fd);
}
int main(int argc,char **argv)
{
	if (argc!=3) return 2;
	if ((strcmp(argv[1],"--tx-only") && send_set(argv[1],0)) || send_set(argv[2],1)) {perror("test frames");return 1;}
	return 0;
}
