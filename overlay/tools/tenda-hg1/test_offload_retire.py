#!/usr/bin/env python3
"""Execute the production offload withdrawal worker and register gate."""
from pathlib import Path
import os
import re
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class OffloadRetirementTests(unittest.TestCase):
    def test_wan_vlan_actions(self):
        core = (GPON / 'gpon_flow_offload.c').read_text()
        header = (GPON / 'gpon_flow_offload.h').read_text()
        family = (ETH / 'rtl9602c_l34_tc.c').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-tc-vlan-') as name:
            tmp = Path(name)
            start = header.index('struct gpon_flow_act {')
            (tmp / 'flow_act.inc').write_text(header[start:header.index('\n};', start) + 3])
            start = core.index('static bool gpon_flow_vlan_carry(')
            end = core.index('static int gpon_flow_entry_retire(', start)
            (tmp / 'flow_decode.inc').write_text(core[start:end])
            start = family.index('static const struct gpon_flow_ops rtl9602c_l34_flow_ops =')
            ops = family[start:family.index('\n};', start)]
            fields = re.findall(r'^\s*(\.wan_vlan(?:_vid_only)?\s*=\s*[^,]+,)', ops, re.M)
            (tmp / 'l34_vlan_ops.inc').write_text('\n'.join(fields))
            self.run_component(tmp, 'l34_vlan_action_test.c')

    def test_live_pppoe_route(self):
        source = (GPON / 'gpon_edge.c').read_text()
        header = (GPON / 'gpon_edge.h').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-pppoe-edge-') as name:
            tmp = Path(name)
            struct_start = header.index('struct gpon_edge {')
            struct_end = header.index('\n};', struct_start) + 3
            start = source.index('static struct net_device *gpon_edge_l3_dev(')
            end = source.index('int gpon_edge_read_v6(', start)
            tail = source.index('int gpon_edge_read(', end)
            (tmp / 'pppoe_edge.inc').write_text(
                header[struct_start:struct_end] + '\n\n' + source[start:end] + source[tail:])
            self.run_component(tmp, 'l34_pppoe_test.c')

    def test_managed_client_neighbour(self):
        driver = (ETH / 'rtl9602c_l34.c').read_text()
        tc = (ETH / 'rtl9602c_l34_tc.c').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-l34-client-') as name:
            tmp = Path(name)
            for file, source, names in (
                ('client_tables.inc', driver, (
                    'static int l34_neigh_clear(', 'static int l34_neigh_del(',
                    'static bool l34_peer_mac(', 'static int __maybe_unused l34_neigh_add(')),
                ('client_offload.inc', tc, (
                    'static int rtl9602c_l34_claim_lan(', 'static int rtl9602c_l34_op_install(',
                    'static int rtl9602c_l34_op_remove(', 'static int rtl9602c_l34_op_stats(',
                    'static int rtl9602c_l34_neigh_event(')),
            ):
                bodies = []
                for signature in names:
                    start = source.rindex(signature)
                    bodies.append(source[start:source.index('\n}\n', start) + 3])
                (tmp / file).write_text('\n'.join(bodies))
            self.run_component(tmp, 'l34_client_neighbour_test.c')

    def test_multicast_ownership_after_failed_programming(self):
        source = (ETH / 'rtl9602c_ipmc.c').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-ipmc-retire-') as name:
            tmp = Path(name)
            functions = []
            for signature in ('static void ipmc_apply(', 'static int rtl9602c_ipmc_quiesce('):
                start = source.index(signature)
                end = source.index('\n}\n', start) + 3
                functions.append(source[start:end])
            (tmp / 'ipmc_ownership.inc').write_text('\n'.join(functions))
            definitions = []
            for macro in ('IPMC_TRAN', 'LUT_CFG_IPMC_DIP_HASH'):
                definitions.append(re.search(r'^#define\s+' + macro + r'[^\n]+',
                                             source, re.M).group(0))
            registers = (ETH / 'luna_eth_regs.h').read_text()
            definitions.append(re.search(r'^#define\s+SW_LUT_CFG\s+[^\n]+',
                                         registers, re.M).group(0))
            (tmp / 'ipmc_registers.inc').write_text('\n'.join(definitions) + '\n')
            self.run_component(tmp, 'ipmc_retire_test.c')

    def test_ownership_gate_and_pending_install(self):
        source = (ETH / 'rtl9602c_l34.c').read_text()
        header = (ETH / 'rtl9602c_l34.h').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-offload-retire-') as name:
            tmp = Path(name)
            start = header.index('static inline bool rtl9602c_l34_programming_blocked(')
            functions = [header[start:header.index('\n}\n', start) + 3],
                         (ETH / 'luna_l34_gate.inc').read_text()]
            for signature in ('static int l34_engine_on(', 'int rtl9602c_l34_quiesce(',
                              'int rtl9602c_l34_wan_release('):
                start = source.index(signature)
                end = source.index('\n}\n', start) + 3
                functions.append(source[start:end])
            (tmp / 'offload_engine.inc').write_text('\n'.join(functions))
            # Use the driver's register definitions, including chip offsets;
            # duplicated constants would let the modeled boundary drift.
            names = ('L34_CLR', 'L34_GLB_CFG', 'L34_SWTCR0',
                     'L34_SWTCR0_NATMODE_SH', 'L34_SWTCR0_LIMDBC_SH',
                     'L34_SWTCR0_V4FLRT_EN', 'L34_SWTCR0_V6FLRT_EN',
                     'L34_SWTCR0_TTL_MINUS', 'L34_SWTCR0_FRAG2CPU',
                     'L34_NETIF_WAN', 'L34_RT_CPU_SLOT_OFF', 'L34_RT_POOL_BASE', 'L34_ARP_WAN_BASE',
                     'L34_WORDS_NETIF', 'L34_WORDS_L3ROUTE', 'L34_WORDS_NEXTHOP',
                     'L34_WORDS_EXTIP', 'L34_WORDS_PPPOE', 'L34_WORDS_ARP')
            definitions = [re.search(r'^#define\s+' + name + r'\s+[^\n]+',
                                     header, re.M).group(0) for name in names]
            start = header.index('#define RTL9602C_IPMC_SUPPORTED')
            definitions.append(header[start:header.index('\n\n', start)])
            self.assertIn('#if RTL9602C_IPMC_SUPPORTED', (ETH/'rtl9602c_ipmc.c').read_text())
            self.assertIn('#if RTL9602C_IPMC_SUPPORTED', (ETH/'hg1_offload_retire.inc').read_text())
            start = header.index('enum l34_tbl {')
            definitions.append(header[start:header.index('\n};', start) + 3])
            (tmp / 'offload_registers.inc').write_text('\n'.join(definitions) + '\n')
            tc = (ETH / 'rtl9602c_l34_tc.c').read_text()
            functions = []
            for signature in ('static int rtl9602c_l34_close_edge(', 'static int rtl9602c_l34_retire_edge(',
                              'static void rtl9602c_l34_retire_work(', 'static bool rtl9602c_l34_watches(',
                              'static void rtl9602c_l34_schedule_retirement(',
                              'static int rtl9602c_l34_inetaddr_event(', 'static int rtl9602c_l34_netdev_event('):
                start = tc.index(signature)
                functions.append(tc[start:tc.index('\n}\n', start) + 3])
            (tmp / 'offload_session.inc').write_text('\n'.join(functions))
            gpon = (ETH / 'luna_gpon.c').read_text().replace(
                '#include "luna_activation.inc"', (ETH / 'luna_activation.inc').read_text())
            registers = (ETH / 'luna_gpon_regs.h').read_text()
            names = ('GPON_GTC_US_CFG', 'GPON_US_CFG_BEN_POLAR',
                     'GPON_GTC_US_PLOAM_CFG', 'GPON_GTC_US_PLOAM_IND',
                     'GPON_GTC_US_WRITE_PROTECT', 'GPON_US_WP_UNLOCK',
                     'GPON_GTC_US_PROC_MODE', 'GPON_US_WP_LOCK', 'PI_PONIP_CTL_US',
                     'GPON_US_CFG_VAL', 'GPON_US_PLM_CRC_GEN_EN',
                     'GPON_US_PLM_ONUID_OVRD', 'PLM_US_QUEUE_NOMSG')
            definitions = []
            for name in names:
                line = re.search(r'^#define\s+' + name + r'\s+[^\n]+', registers, re.M).group(0)
                definitions.append(line.split('/*', 1)[0].rstrip())
            (tmp / 'optical_registers.inc').write_text('\n'.join(definitions) + '\n')
            resets = []
            for signature in ('static int luna_data_offload_quiesce(',
                              'static int luna_data_offload_block(',
                              'static void luna_data_suspend(',
                              'int luna_gpon_nic_reset_begin(',
                              'void luna_gpon_nic_reset_abort(',
                              'void luna_gpon_nic_reset_end(',
                              'static bool luna_gtc_upstream_closed(',
                              'static bool luna_upstream_closed(',
                              'static void luna_close_gtc_upstream(',
                              'static void luna_close_upstream(',
                              'static int luna_stage_error(',
                              'static int luna_quiesce_begin_mode_locked(',
                              'static int luna_quiesce_begin_locked(',
                              'static int luna_quiesce_finish_stage(',
                              'static int luna_quiesce_finish_locked(',
                              'static int luna_quiesce_locked(',
                              'static int luna_activate_locked('):
                # Some helpers also have a prototype near the module parameters.
                start = next(m.start() for m in re.finditer(re.escape(signature), gpon)
                             if gpon[gpon.index(')', m.start()) + 1:].startswith('\n{'))
                end = gpon.index('\n}\n', start) + 3
                resets.append(gpon[start:end])
            optical = (ETH / 'luna_hg1_optics.inc').read_text()
            for signature in ('static bool hg1_admin_retire_allowed(',
                              'static int hg1_optics_stop_mode_locked(',
                              'static int hg1_optics_stop_locked('):
                start = optical.index(signature)
                resets.append(optical[start:optical.index('\n}\n', start) + 3])
            (tmp / 'offload_reset.inc').write_text('\n'.join(resets))
            identity = (GPON / 'gpon_omci_me.h').read_text()
            identity = identity[identity.index('struct omci_identity {'):
                                identity.index('/* The /proc/gpon line userspace reads')]
            omci = (GPON / 'gpon_omci_me.c').read_text()
            defaults = omci[omci.index('static const struct omci_identity omci_id_default_bytes'):
                            omci.index('#define OMCI_ID_ASSERT')]
            fields = omci[omci.index('static const struct { u8 off, size; bool numeric; } omci_id_fields'):
                          omci.index('const char *const omci_id_names')]
            parser = omci[omci.index('void omci_id_default('):omci.index('enum omci_id_field omci_id_set_named(')]
            (tmp / 'wan_vid_identity.inc').write_text(identity)
            (tmp / 'wan_vid_parser.inc').write_text(defaults + fields + parser)
            parameters = gpon[gpon.index('static char *onu_omci_id[OMCI_ID_FIELDS]'):
                              gpon.index('#define LUNA_OMCI_ID_PARAM')]
            (tmp / 'wan_vid_param.inc').write_text(parameters)
            self.run_component(tmp, 'offload_retire_test.c')
            self.run_component(tmp, 'offload_retire_test.c',
                               ['-DHG1_OFFLOAD_IPMC', '-DCONFIG_IP_MROUTE=1',
                                '-DCONFIG_BRIDGE_IGMP_SNOOPING=1', '-DCONFIG_NET_SWITCHDEV=1'])

    def run_component(self, tmp, filename, extra_flags=()):
        flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-I' + str(tmp), '-I' + str(ETH), *extra_flags]
        test = str(ROOT / 'tools/tenda-hg1' / filename)
        host = tmp / 'host'
        subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                        '-pthread', *flags, test, '-o', str(host)], check=True)
        subprocess.run([str(host)], check=True, timeout=45)
        cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
        mips = tmp / 'mips'
        subprocess.run([str(cc), '-DHG1_OFFLOAD_MIPS', '-static', '-nostdlib',
                        '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                        '-fno-pic', '-mno-abicalls', '-G0', '-Wl,-e,_start',
                        '-Wl,--section-start=.bss=0x500000',
                        '-msoft-float', '-mips32', '-mfix-rlx',
                        '-mno-branch-likely', '-fno-schedule-insns2', *flags,
                        test, str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                        '-lgcc', '-o', str(mips)], check=True,
                       env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
        subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True, timeout=45)


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    unittest.main()
