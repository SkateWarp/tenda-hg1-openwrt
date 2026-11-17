"""NOR geometry shared by the HG1 image builders and host validators."""

LAYOUT = 'hg1-stock-single-v3'
ERASE_SIZE = 0x1000
START = 0x076000
ROOT = 0x280000
OVERLAY = 0x660000
END = 0x800000
KERNEL_LIMIT = ROOT - START
ROOTFS_LIMIT = OVERLAY - ROOT
OVERLAY_SIZE = END - OVERLAY

PARTITIONS = (
    ('boot', 0x000000, 0x040000),
    ('env', 0x040000, 0x002000),
    ('env2', 0x042000, 0x002000),
    ('config', 0x044000, START - 0x044000),
    ('k0', START, KERNEL_LIMIT),
    ('r0', ROOT, ROOTFS_LIMIT),
    ('rootfs_data', OVERLAY, OVERLAY_SIZE),
)
