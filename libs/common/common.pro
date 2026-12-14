TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = common
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE

INCLUDEPATH += \
    $$PWD/../../src/build/subprojects/dtc/libfdt \
    $$PWD/../../src/subprojects/dtc/libfdt \
    $$PWD/../../src/build \
    $$PWD/../../src/. \
    $$PWD/../../src/include \
    $$PWD/../../src/host/include/x86_64 \
    $$PWD/../../src/host/include/generic \
    $$PWD/../../src/tcg/i386

SOURCES += \
    $$PWD/../../src/accel/accel-blocker.c \
    $$PWD/../../src/accel/accel-system.c \
    $$PWD/../../src/accel/dummy-cpus.c \
    $$PWD/../../src/accel/tcg/cpu-exec-common.c \
    $$PWD/../../src/accel/tcg/icount-common.c \
    $$PWD/../../src/accel/tcg/monitor.c \
    $$PWD/../../src/audio/audio-hmp-cmds.c \
    $$PWD/../../src/audio/audio.c \
    $$PWD/../../src/audio/mixeng.c \
    $$PWD/../../src/audio/noaudio.c \
    $$PWD/../../src/audio/wavaudio.c \
    $$PWD/../../src/audio/wavcapture.c \
    $$PWD/../../src/backends/confidential-guest-support.c \
    $$PWD/../../src/backends/cryptodev-builtin.c \
    $$PWD/../../src/backends/cryptodev-hmp-cmds.c \
    $$PWD/../../src/backends/cryptodev-vhost.c \
    $$PWD/../../src/backends/cryptodev.c \
    $$PWD/../../src/backends/host_iommu_device.c \
    $$PWD/../../src/backends/hostmem-file.c \
    $$PWD/../../src/backends/hostmem-memfd.c \
    $$PWD/../../src/backends/hostmem-ram.c \
    $$PWD/../../src/backends/hostmem-shm.c \
    $$PWD/../../src/backends/hostmem.c \
    $$PWD/../../src/backends/iommufd.c \
    $$PWD/../../src/backends/rng-builtin.c \
    $$PWD/../../src/backends/rng-egd.c \
    $$PWD/../../src/backends/rng-random.c \
    $$PWD/../../src/backends/rng.c \
    $$PWD/../../src/backends/spdm-socket.c \
    $$PWD/../../src/block/blkreplay.c \
    $$PWD/../../src/block/block-ram-registrar.c \
    $$PWD/../../src/block/monitor/block-hmp-cmds.c \
    $$PWD/../../src/block/qapi-sysemu.c \
    $$PWD/../../src/chardev/char-hmp-cmds.c \
    $$PWD/../../src/chardev/msmouse.c \
    $$PWD/../../src/chardev/testdev.c \
    $$PWD/../../src/chardev/wctablet.c \
    $$PWD/../../src/cpu-common.c \
    $$PWD/../../src/disas/disas-common.c \
    $$PWD/../../src/disas/disas-host.c \
    $$PWD/../../src/disas/disas-mon.c \
    $$PWD/../../src/disas/disas-target.c \
    $$PWD/../../src/disas/objdump.c \
    $$PWD/../../src/dump/dump-hmp-cmds.c \
    $$PWD/../../src/dump/dump.c \
    $$PWD/../../src/ebpf/ebpf_rss-stub.c \
    $$PWD/../../src/fsdev/qemu-fsdev-dummy.c \
    $$PWD/../../src/fsdev/qemu-fsdev-opts.c \
    $$PWD/../../src/fsdev/qemu-fsdev-throttle.c \
    $$PWD/../../src/gdbstub/syscalls.c \
    $$PWD/../../src/hw/acpi/acpi-cpu-hotplug-stub.c \
    $$PWD/../../src/hw/acpi/acpi-pci-hotplug-stub.c \
    $$PWD/../../src/hw/acpi/acpi-qmp-cmds.c \
    $$PWD/../../src/hw/acpi/acpi-x86-stub.c \
    $$PWD/../../src/hw/acpi/acpi_interface.c \
    $$PWD/../../src/hw/acpi/aml-build.c \
    $$PWD/../../src/hw/acpi/bios-linker-loader.c \
    $$PWD/../../src/hw/acpi/core.c \
    $$PWD/../../src/hw/acpi/cxl.c \
    $$PWD/../../src/hw/acpi/erst.c \
    $$PWD/../../src/hw/acpi/generic_event_device.c \
    $$PWD/../../src/hw/acpi/ghes.c \
    $$PWD/../../src/hw/acpi/hmat.c \
    $$PWD/../../src/hw/acpi/ipmi-stub.c \
    $$PWD/../../src/hw/acpi/memory_hotplug.c \
    $$PWD/../../src/hw/acpi/nvdimm.c \
    $$PWD/../../src/hw/acpi/pci-bridge-stub.c \
    $$PWD/../../src/hw/acpi/pci.c \
    $$PWD/../../src/hw/acpi/utils.c \
    $$PWD/../../src/hw/acpi/viot.c \
    $$PWD/../../src/hw/arm/smmu-common.c \
    $$PWD/../../src/hw/audio/ac97.c \
    $$PWD/../../src/hw/audio/es1370.c \
    $$PWD/../../src/hw/audio/hda-codec.c \
    $$PWD/../../src/hw/audio/intel-hda.c \
    $$PWD/../../src/hw/audio/soundhw.c \
    $$PWD/../../src/hw/audio/virtio-snd-pci.c \
    $$PWD/../../src/hw/audio/virtio-snd.c \
    $$PWD/../../src/hw/block/block.c \
    $$PWD/../../src/hw/block/cdrom.c \
    $$PWD/../../src/hw/block/hd-geometry.c \
    $$PWD/../../src/hw/block/pflash_cfi01.c \
    $$PWD/../../src/hw/char/ipoctal232.c \
    $$PWD/../../src/hw/char/pl011.c \
    $$PWD/../../src/hw/char/serial-mm.c \
    $$PWD/../../src/hw/char/serial-pci-multi.c \
    $$PWD/../../src/hw/char/serial-pci.c \
    $$PWD/../../src/hw/char/serial.c \
    $$PWD/../../src/hw/char/virtio-console.c \
    $$PWD/../../src/hw/core/clock-vmstate.c \
    $$PWD/../../src/hw/core/cpu-common.c \
    $$PWD/../../src/hw/core/cpu-sysemu.c \
    $$PWD/../../src/hw/core/fw-path-provider.c \
    $$PWD/../../src/hw/core/generic-loader.c \
    $$PWD/../../src/hw/core/gpio.c \
    $$PWD/../../src/hw/core/guest-loader.c \
    $$PWD/../../src/hw/core/hotplug.c \
    $$PWD/../../src/hw/core/loader.c \
    $$PWD/../../src/hw/core/machine-hmp-cmds.c \
    $$PWD/../../src/hw/core/machine-qmp-cmds.c \
    $$PWD/../../src/hw/core/machine-smp.c \
    $$PWD/../../src/hw/core/machine.c \
    $$PWD/../../src/hw/core/nmi.c \
    $$PWD/../../src/hw/core/null-machine.c \
    $$PWD/../../src/hw/core/numa.c \
    $$PWD/../../src/hw/core/platform-bus.c \
    $$PWD/../../src/hw/core/ptimer.c \
    $$PWD/../../src/hw/core/qdev-fw.c \
    $$PWD/../../src/hw/core/qdev-hotplug.c \
    $$PWD/../../src/hw/core/qdev-properties-system.c \
    $$PWD/../../src/hw/core/reset.c \
    $$PWD/../../src/hw/core/sysbus-fdt.c \
    $$PWD/../../src/hw/core/sysbus.c \
    $$PWD/../../src/hw/core/vm-change-state-handler.c \
    $$PWD/../../src/hw/cpu/core.c \
    $$PWD/../../src/hw/cxl/cxl-cdat.c \
    $$PWD/../../src/hw/cxl/cxl-component-utils.c \
    $$PWD/../../src/hw/cxl/cxl-device-utils.c \
    $$PWD/../../src/hw/cxl/cxl-events.c \
    $$PWD/../../src/hw/cxl/cxl-host.c \
    $$PWD/../../src/hw/cxl/cxl-mailbox-utils.c \
    $$PWD/../../src/hw/cxl/switch-mailbox-cci.c \
    $$PWD/../../src/hw/display/acpi-vga.c \
    $$PWD/../../src/hw/display/ati.c \
    $$PWD/../../src/hw/display/ati_2d.c \
    $$PWD/../../src/hw/display/ati_dbg.c \
    $$PWD/../../src/hw/display/bochs-display.c \
    $$PWD/../../src/hw/display/cirrus_vga.c \
    $$PWD/../../src/hw/display/edid-generate.c \
    $$PWD/../../src/hw/display/edid-region.c \
    $$PWD/../../src/hw/display/i2c-ddc.c \
    $$PWD/../../src/hw/display/ramfb-standalone.c \
    $$PWD/../../src/hw/display/ramfb.c \
    $$PWD/../../src/hw/display/vga-pci.c \
    $$PWD/../../src/hw/display/vga.c \
    $$PWD/../../src/hw/display/virtio-dmabuf.c \
    $$PWD/../../src/hw/display/virtio-gpu-base.c \
    $$PWD/../../src/hw/display/virtio-gpu-pci.c \
    $$PWD/../../src/hw/display/virtio-gpu-udmabuf.c \
    $$PWD/../../src/hw/display/virtio-gpu.c \
    $$PWD/../../src/hw/gpio/gpio_key.c \
    $$PWD/../../src/hw/gpio/gpio_pwr.c \
    $$PWD/../../src/hw/gpio/pl061.c \
    $$PWD/../../src/hw/i2c/bitbang_i2c.c \
    $$PWD/../../src/hw/i2c/core.c \
    $$PWD/../../src/hw/ide/ahci.c \
    $$PWD/../../src/hw/ide/atapi.c \
    $$PWD/../../src/hw/ide/cf.c \
    $$PWD/../../src/hw/ide/core.c \
    $$PWD/../../src/hw/ide/ich.c \
    $$PWD/../../src/hw/ide/ide-bus.c \
    $$PWD/../../src/hw/ide/ide-dev.c \
    $$PWD/../../src/hw/input/hid.c \
    $$PWD/../../src/hw/input/virtio-input-hid.c \
    $$PWD/../../src/hw/input/virtio-input-host.c \
    $$PWD/../../src/hw/input/virtio-input.c \
    $$PWD/../../src/hw/intc/arm_gic.c \
    $$PWD/../../src/hw/intc/arm_gic_common.c \
    $$PWD/../../src/hw/intc/arm_gicv2m.c \
    $$PWD/../../src/hw/intc/arm_gicv3.c \
    $$PWD/../../src/hw/intc/arm_gicv3_common.c \
    $$PWD/../../src/hw/intc/arm_gicv3_dist.c \
    $$PWD/../../src/hw/intc/arm_gicv3_its.c \
    $$PWD/../../src/hw/intc/arm_gicv3_its_common.c \
    $$PWD/../../src/hw/intc/arm_gicv3_redist.c \
    $$PWD/../../src/hw/intc/intc.c \
    $$PWD/../../src/hw/intc/ioapic-stub.c \
    $$PWD/../../src/hw/ipack/ipack.c \
    $$PWD/../../src/hw/ipack/tpci200.c \
    $$PWD/../../src/hw/mem/cxl_type3.c \
    $$PWD/../../src/hw/mem/memory-device.c \
    $$PWD/../../src/hw/mem/nvdimm.c \
    $$PWD/../../src/hw/mem/pc-dimm.c \
    $$PWD/../../src/hw/misc/armv7m_ras.c \
    $$PWD/../../src/hw/misc/axp2xx.c \
    $$PWD/../../src/hw/misc/ivshmem.c \
    $$PWD/../../src/hw/misc/pvpanic-pci.c \
    $$PWD/../../src/hw/misc/pvpanic.c \
    $$PWD/../../src/hw/misc/unimp.c \
    $$PWD/../../src/hw/misc/vmcoreinfo.c \
    $$PWD/../../src/hw/net/can/can_kvaser_pci.c \
    $$PWD/../../src/hw/net/can/can_mioe3680_pci.c \
    $$PWD/../../src/hw/net/can/can_pcm3680_pci.c \
    $$PWD/../../src/hw/net/can/can_sja1000.c \
    $$PWD/../../src/hw/net/can/ctucan_core.c \
    $$PWD/../../src/hw/net/can/ctucan_pci.c \
    $$PWD/../../src/hw/net/e1000.c \
    $$PWD/../../src/hw/net/e1000e.c \
    $$PWD/../../src/hw/net/e1000e_core.c \
    $$PWD/../../src/hw/net/e1000x_common.c \
    $$PWD/../../src/hw/net/eepro100.c \
    $$PWD/../../src/hw/net/igb.c \
    $$PWD/../../src/hw/net/igb_core.c \
    $$PWD/../../src/hw/net/igbvf.c \
    $$PWD/../../src/hw/net/ne2000-pci.c \
    $$PWD/../../src/hw/net/ne2000.c \
    $$PWD/../../src/hw/net/net_rx_pkt.c \
    $$PWD/../../src/hw/net/net_tx_pkt.c \
    $$PWD/../../src/hw/net/pcnet-pci.c \
    $$PWD/../../src/hw/net/pcnet.c \
    $$PWD/../../src/hw/net/rocker/rocker-hmp-cmds.c \
    $$PWD/../../src/hw/net/rocker/rocker.c \
    $$PWD/../../src/hw/net/rocker/rocker_desc.c \
    $$PWD/../../src/hw/net/rocker/rocker_fp.c \
    $$PWD/../../src/hw/net/rocker/rocker_of_dpa.c \
    $$PWD/../../src/hw/net/rocker/rocker_world.c \
    $$PWD/../../src/hw/net/rtl8139.c \
    $$PWD/../../src/hw/net/tulip.c \
    $$PWD/../../src/hw/net/vhost_net-stub.c \
    $$PWD/../../src/hw/net/vmxnet3.c \
    $$PWD/../../src/hw/nvme/ctrl.c \
    $$PWD/../../src/hw/nvme/dif.c \
    $$PWD/../../src/hw/nvme/nguid.c \
    $$PWD/../../src/hw/nvme/ns.c \
    $$PWD/../../src/hw/nvme/subsys.c \
    $$PWD/../../src/hw/nvram/eeprom93xx.c \
    $$PWD/../../src/hw/nvram/fw_cfg-interface.c \
    $$PWD/../../src/hw/nvram/fw_cfg.c \
    $$PWD/../../src/hw/pci-bridge/cxl_downstream.c \
    $$PWD/../../src/hw/pci-bridge/cxl_root_port.c \
    $$PWD/../../src/hw/pci-bridge/cxl_upstream.c \
    $$PWD/../../src/hw/pci-bridge/gen_pcie_root_port.c \
    $$PWD/../../src/hw/pci-bridge/i82801b11.c \
    $$PWD/../../src/hw/pci-bridge/ioh3420.c \
    $$PWD/../../src/hw/pci-bridge/pci_bridge_dev.c \
    $$PWD/../../src/hw/pci-bridge/pci_expander_bridge.c \
    $$PWD/../../src/hw/pci-bridge/pcie_pci_bridge.c \
    $$PWD/../../src/hw/pci-bridge/pcie_root_port.c \
    $$PWD/../../src/hw/pci-bridge/xio3130_downstream.c \
    $$PWD/../../src/hw/pci-bridge/xio3130_upstream.c \
    $$PWD/../../src/hw/pci-host/gpex-acpi.c \
    $$PWD/../../src/hw/pci-host/gpex.c \
    $$PWD/../../src/hw/pci/msi.c \
    $$PWD/../../src/hw/pci/msix.c \
    $$PWD/../../src/hw/pci/pci-hmp-cmds.c \
    $$PWD/../../src/hw/pci/pci-qmp-cmds.c \
    $$PWD/../../src/hw/pci/pci.c \
    $$PWD/../../src/hw/pci/pci_bridge.c \
    $$PWD/../../src/hw/pci/pci_host.c \
    $$PWD/../../src/hw/pci/pcie.c \
    $$PWD/../../src/hw/pci/pcie_aer.c \
    $$PWD/../../src/hw/pci/pcie_doe.c \
    $$PWD/../../src/hw/pci/pcie_host.c \
    $$PWD/../../src/hw/pci/pcie_port.c \
    $$PWD/../../src/hw/pci/pcie_sriov.c \
    $$PWD/../../src/hw/pci/shpc.c \
    $$PWD/../../src/hw/pci/slotid_cap.c \
    $$PWD/../../src/hw/rtc/pl031.c \
    $$PWD/../../src/hw/scsi/emulation.c \
    $$PWD/../../src/hw/scsi/esp-pci.c \
    $$PWD/../../src/hw/scsi/esp.c \
    $$PWD/../../src/hw/scsi/lsi53c895a.c \
    $$PWD/../../src/hw/scsi/megasas.c \
    $$PWD/../../src/hw/scsi/mptconfig.c \
    $$PWD/../../src/hw/scsi/mptendian.c \
    $$PWD/../../src/hw/scsi/mptsas.c \
    $$PWD/../../src/hw/scsi/scsi-bus.c \
    $$PWD/../../src/hw/scsi/scsi-disk.c \
    $$PWD/../../src/hw/scsi/scsi-generic.c \
    $$PWD/../../src/hw/scsi/virtio-scsi-dataplane.c \
    $$PWD/../../src/hw/scsi/vmw_pvscsi.c \
    $$PWD/../../src/hw/sd/core.c \
    $$PWD/../../src/hw/sd/sd.c \
    $$PWD/../../src/hw/sd/sdhci-pci.c \
    $$PWD/../../src/hw/sd/sdhci.c \
    $$PWD/../../src/hw/smbios/smbios.c \
    $$PWD/../../src/hw/smbios/smbios_legacy_stub.c \
    $$PWD/../../src/hw/smbios/smbios_type_38-stub.c \
    $$PWD/../../src/hw/timer/arm_timer.c \
    $$PWD/../../src/hw/timer/armv7m_systick.c \
    $$PWD/../../src/hw/ufs/lu.c \
    $$PWD/../../src/hw/ufs/ufs.c \
    $$PWD/../../src/hw/usb/bus.c \
    $$PWD/../../src/hw/usb/combined-packet.c \
    $$PWD/../../src/hw/usb/core.c \
    $$PWD/../../src/hw/usb/desc-msos.c \
    $$PWD/../../src/hw/usb/desc.c \
    $$PWD/../../src/hw/usb/dev-audio.c \
    $$PWD/../../src/hw/usb/dev-hid.c \
    $$PWD/../../src/hw/usb/dev-hub.c \
    $$PWD/../../src/hw/usb/dev-mtp.c \
    $$PWD/../../src/hw/usb/dev-network.c \
    $$PWD/../../src/hw/usb/dev-serial.c \
    $$PWD/../../src/hw/usb/dev-smartcard-reader.c \
    $$PWD/../../src/hw/usb/dev-storage-bot.c \
    $$PWD/../../src/hw/usb/dev-storage-classic.c \
    $$PWD/../../src/hw/usb/dev-storage.c \
    $$PWD/../../src/hw/usb/dev-uas.c \
    $$PWD/../../src/hw/usb/dev-wacom.c \
    $$PWD/../../src/hw/usb/hcd-ehci-pci.c \
    $$PWD/../../src/hw/usb/hcd-ehci-sysbus.c \
    $$PWD/../../src/hw/usb/hcd-ehci.c \
    $$PWD/../../src/hw/usb/hcd-ohci-pci.c \
    $$PWD/../../src/hw/usb/hcd-ohci-sysbus.c \
    $$PWD/../../src/hw/usb/hcd-ohci.c \
    $$PWD/../../src/hw/usb/hcd-uhci.c \
    $$PWD/../../src/hw/usb/hcd-xhci-nec.c \
    $$PWD/../../src/hw/usb/hcd-xhci-pci.c \
    $$PWD/../../src/hw/usb/hcd-xhci.c \
    $$PWD/../../src/hw/usb/imx-usb-phy.c \
    $$PWD/../../src/hw/usb/libhw.c \
    $$PWD/../../src/hw/usb/pcap.c \
    $$PWD/../../src/hw/usb/u2f-passthru.c \
    $$PWD/../../src/hw/usb/u2f.c \
    $$PWD/../../src/hw/virtio/vhost-stub.c \
    $$PWD/../../src/hw/virtio/virtio-acpi.c \
    $$PWD/../../src/hw/virtio/virtio-bus.c \
    $$PWD/../../src/hw/virtio/virtio-crypto.c \
    $$PWD/../../src/hw/virtio/virtio-hmp-cmds.c \
    $$PWD/../../src/hw/virtio/virtio-iommu.c \
    $$PWD/../../src/hw/virtio/virtio-mmio.c \
    $$PWD/../../src/hw/virtio/virtio-pci.c \
    $$PWD/../../src/hw/watchdog/watchdog.c \
    $$PWD/../../src/hw/watchdog/wdt_i6300esb.c \
    $$PWD/../../src/migration/block-dirty-bitmap.c \
    $$PWD/../../src/migration/channel-block.c \
    $$PWD/../../src/migration/channel.c \
    $$PWD/../../src/migration/colo-stubs.c \
    $$PWD/../../src/migration/cpu-throttle.c \
    $$PWD/../../src/migration/dirtyrate.c \
    $$PWD/../../src/migration/exec.c \
    $$PWD/../../src/migration/fd.c \
    $$PWD/../../src/migration/file.c \
    $$PWD/../../src/migration/global_state.c \
    $$PWD/../../src/migration/migration-hmp-cmds.c \
    $$PWD/../../src/migration/migration.c \
    $$PWD/../../src/migration/multifd-nocomp.c \
    $$PWD/../../src/migration/multifd-zero-page.c \
    $$PWD/../../src/migration/multifd-zlib.c \
    $$PWD/../../src/migration/multifd.c \
    $$PWD/../../src/migration/options.c \
    $$PWD/../../src/migration/postcopy-ram.c \
    $$PWD/../../src/migration/savevm.c \
    $$PWD/../../src/migration/socket.c \
    $$PWD/../../src/migration/threadinfo.c \
    $$PWD/../../src/migration/tls.c \
    $$PWD/../../src/monitor/fds.c \
    $$PWD/../../src/monitor/hmp-cmds.c \
    $$PWD/../../src/monitor/hmp.c \
    $$PWD/../../src/monitor/qemu-config-qmp.c \
    $$PWD/../../src/monitor/qmp-cmds.c \
    $$PWD/../../src/net/announce.c \
    $$PWD/../../src/net/can/can_core.c \
    $$PWD/../../src/net/can/can_host.c \
    $$PWD/../../src/net/can/can_socketcan.c \
    $$PWD/../../src/net/checksum.c \
    $$PWD/../../src/net/colo-stubs.c \
    $$PWD/../../src/net/dgram.c \
    $$PWD/../../src/net/dump.c \
    $$PWD/../../src/net/eth.c \
    $$PWD/../../src/net/filter-buffer.c \
    $$PWD/../../src/net/filter-mirror.c \
    $$PWD/../../src/net/filter-replay.c \
    $$PWD/../../src/net/filter.c \
    $$PWD/../../src/net/hub.c \
    $$PWD/../../src/net/net-hmp-cmds.c \
    $$PWD/../../src/net/net.c \
    $$PWD/../../src/net/wifi-ap-options.c \
    $$PWD/../../src/net/queue.c \
    $$PWD/../../src/net/slirp.c \
    $$PWD/../../src/net/socket.c \
    $$PWD/../../src/net/stream.c \
    $$PWD/../../src/net/tap-linux.c \
    $$PWD/../../src/net/tap.c \
    $$PWD/../../src/net/util.c \
    $$PWD/../../src/page-vary-common.c \
    $$PWD/../../src/qom/qom-hmp-cmds.c \
    $$PWD/../../src/replay/replay-audio.c \
    $$PWD/../../src/replay/replay-char.c \
    $$PWD/../../src/replay/replay-debugging.c \
    $$PWD/../../src/replay/replay-events.c \
    $$PWD/../../src/replay/replay-input.c \
    $$PWD/../../src/replay/replay-internal.c \
    $$PWD/../../src/replay/replay-net.c \
    $$PWD/../../src/replay/replay-random.c \
    $$PWD/../../src/replay/replay-snapshot.c \
    $$PWD/../../src/replay/replay-time.c \
    $$PWD/../../src/replay/replay.c \
    $$PWD/../../src/stats/stats-hmp-cmds.c \
    $$PWD/../../src/stats/stats-qmp-cmds.c \
    $$PWD/../../src/system/async-teardown.c \
    $$PWD/../../src/system/balloon.c \
    $$PWD/../../src/system/bootdevice.c \
    $$PWD/../../src/system/cpu-timers.c \
    $$PWD/../../src/system/cpus.c \
    $$PWD/../../src/system/datadir.c \
    $$PWD/../../src/system/device_tree.c \
    $$PWD/../../src/system/dirtylimit.c \
    $$PWD/../../src/system/dma-helpers.c \
    $$PWD/../../src/system/globals.c \
    $$PWD/../../src/system/memory_mapping.c \
    $$PWD/../../src/system/qdev-monitor.c \
    $$PWD/../../src/system/qtest.c \
    $$PWD/../../src/system/rtc.c \
    $$PWD/../../src/system/runstate-action.c \
    $$PWD/../../src/system/runstate-hmp-cmds.c \
    $$PWD/../../src/system/runstate.c \
    $$PWD/../../src/system/simuliface.c \
    $$PWD/../../src/system/tpm-hmp-cmds.c \
    $$PWD/../../src/system/vl.c \
    $$PWD/../../src/trace/trace-hmp-cmds.c \
    $$PWD/../../src/ui/clipboard.c \
    $$PWD/../../src/ui/console-vc-stubs.c \
    $$PWD/../../src/ui/console.c \
    $$PWD/../../src/ui/cursor.c \
    $$PWD/../../src/ui/dmabuf.c \
    $$PWD/../../src/ui/input-barrier.c \
    $$PWD/../../src/ui/input-keymap.c \
    $$PWD/../../src/ui/input-legacy.c \
    $$PWD/../../src/ui/input-linux.c \
    $$PWD/../../src/ui/input.c \
    $$PWD/../../src/ui/kbd-state.c \
    $$PWD/../../src/ui/keymaps.c \
    $$PWD/../../src/ui/qemu-pixman.c \
    $$PWD/../../src/ui/spice-module.c \
    $$PWD/../../src/ui/udmabuf.c \
    $$PWD/../../src/ui/ui-hmp-cmds.c \
    $$PWD/../../src/ui/ui-qmp-cmds.c \
    $$PWD/../../src/ui/util.c \
    $$PWD/../../src/ui/vnc-stubs.c

HEADERS = $$files($$PWD/../../src/*.h, true)

include(../../qemu_host.pri)

win32 {
    SOURCES -= $$PWD/../../src/backends/hostmem-file.c
    SOURCES -= $$PWD/../../src/backends/hostmem-memfd.c
    SOURCES -= $$PWD/../../src/backends/hostmem-shm.c
    SOURCES -= $$PWD/../../src/backends/iommufd.c
    SOURCES -= $$PWD/../../src/backends/rng-random.c
    SOURCES -= $$PWD/../../src/fsdev/qemu-fsdev-dummy.c
    SOURCES -= $$PWD/../../src/fsdev/qemu-fsdev-opts.c
    SOURCES -= $$PWD/../../src/fsdev/qemu-fsdev-throttle.c
    SOURCES -= $$PWD/../../src/hw/display/virtio-gpu-udmabuf.c
    SOURCES += $$PWD/../../src/hw/display/virtio-gpu-udmabuf-stubs.c
    SOURCES -= $$PWD/../../src/hw/misc/ivshmem.c
    SOURCES -= $$PWD/../../src/hw/input/virtio-input-host.c
    SOURCES -= $$PWD/../../src/hw/usb/dev-mtp.c
    SOURCES -= $$PWD/../../src/hw/usb/u2f-passthru.c
    SOURCES -= $$PWD/../../src/net/can/can_socketcan.c
    SOURCES -= $$PWD/../../src/net/tap-linux.c
    SOURCES -= $$PWD/../../src/net/tap.c
    SOURCES -= $$PWD/../../src/system/async-teardown.c
    SOURCES -= $$PWD/../../src/ui/input-linux.c
    SOURCES -= $$PWD/../../src/ui/udmabuf.c
    SOURCES += $$PWD/../../src/net/tap-win32.c
}
