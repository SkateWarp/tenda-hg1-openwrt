# Booting the Ethernet profile from a serial transfer

The policy 24 Ethernet profile started OpenWrt and served its LuCI login after receiving the complete filesystem over an emulated serial console. QEMU ran a big-endian MIPS32 Malta guest with 32 MiB of RAM, a 28 MiB kernel memory limit and no attached disks. The Malta kernel and the signed HG1 diagnostic kernel contain the same 1,536,512-byte initramfs. The guest used its Ethernet adapter only after the transfer to check the management interface. [Serial qualification receipt](serial-handoff.json)

## Transfer

The diagnostic began with an empty 8 MiB tmpfs. Its shell wrote short octal fragments with `printf` to stage the compressed receiver and handoff script. The guest checked the SHA-256 of each compressed and decoded file. The compressed receiver took 4,382 bytes, the compressed handoff script took 2,253 bytes, and their decoded files together occupied 20 KiB on tmpfs after removing the compressed copies.

The receiver uses the U-Boot v2011.12 YMODEM stream parser and a POSIX terminal adapter. This build accepts exactly 3,706,880 bytes, writes to one exclusive temporary filename and restores the terminal mode after transfer. A CRC16 sender using the stock loader's initial block acknowledgement behavior transferred the page-padded SquashFS in 3,620 data frames with zero retries. The guest's SHA-256 matched the signed payload. Renaming the verified file preserved its digest. At that point the tmpfs held 3,628 KiB and had 4,564 KiB available. The 46.66-second transfer measures the emulator. [Exact receiver source and build recipe](receiver-source.tar.gz)

## OpenWrt startup

The signed handoff mounted the SquashFS read-only at `/rom`, retained the input in a read-only tmpfs and created a 4 MiB writable overlay. The guest ran procd as PID 1, started netifd, rpcd and uHTTPd, and returned the genuine LuCI login form over HTTPS. At that sample the overlay used 64 KiB and the kernel reported 5,028 KiB of available memory. Kernel module loading was locked and the optical module was absent. The guest then completed an orderly reboot. Repeating this serial transfer through the physical HG1 bridge remains a separate qualification.

The receipt includes the input signatures, source archive and decoded helper hashes. Two builds of the receiver produced the same stripped big-endian MIPS executable. The receiver size bound, temporary filename and expected digest apply to the specific page-padded policy 24 Ethernet profile in this trial. [Signed RAM handoff source](https://github.com/SkateWarp/tenda-hg1-openwrt/tree/c50e7ff43a085db744f713e72753bd9ee80fba82/tools/ram_handoff)

## Standard sender

A separate guest repeated the complete handoff with the standard lrzsz `sb` YMODEM sender. Both sender and receiver exited successfully. The guest verified the same 3,706,880-byte digest, started the three management services, returned the LuCI login page, and completed a clean reboot. The sender transmitted the same 3,725,247 bytes on the emulated wire in 95.798 seconds. The initial wait after the header was longer in this control. An earlier interrupted trial does not contribute to these results. [Standard-sender receipt](lrzsz-handoff.json)
