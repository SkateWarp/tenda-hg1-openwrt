# Tenda HG1 — OpenWrt con óptica y configuración persistente

Imagen candidata para Tenda HG1, RTL9602C/RLX5281, 32 MiB RAM y 8 MiB NOR.
Base OpenXpon fijada en `17e9e8348e529798e09430a290796ec37ebb1290`, Linux
**6.18.63**. Los cambios propios se conservan aquí con commits firmados.

Esta revisión añade arranque óptico RTL8290B con calibración de cada unidad,
supervisión FSU/DDMI/temperatura/asignaciones upstream, estado óptico en la web,
1 MiB JFFS2 para configuración persistente y paquetes de migración/actualización.
Conserva el binario original de U-Boot; no instala ZRVBoot.

Incluye los modos ya implementados: PPPoE como router con routing, NAT, DHCP y
firewall; IPoE/DHCP e IPv6; passthrough de todas las VLAN de servicio que recibe
esta ONU; y selección de procesamiento normal, aceleración software o L34.
La aceleración hardware sigue desactivada por defecto y marcada experimental.

**No hay un HG1 conectado: la imagen no está validada en hardware.** Los
resultados locales no acreditan arranque, potencia óptica, O5/OMCI, Internet,
persistencia tras reinicios/cortes de energía, throughput ni estabilidad real.
La óptica se inicia automáticamente solo si su preparación por unidad termina
correctamente; un fallo de I/O detiene el servicio y exige reiniciar.
Los eventos térmicos usan sondeo: todavía no hay una IRQ GPIO nativa.
Half bridge no es un modo implementado en esta entrega.

## Imagen e instalación

Mapa `hg1-stock-single-v2`:

| Región | Inicio | Tamaño |
|---|---:|---:|
| Bootloader, entornos y datos de fábrica, protegidos | `0x000000` | `0x076000` |
| Kernel `k0` | `0x076000` | `0x20a000` |
| Rootfs `r0` | `0x280000` | `0x480000` |
| Configuración JFFS2 `rootfs_data` | `0x700000` | `0x100000` |

- `hg1-stock-migration.bin`: escribe únicamente desde `0x76000`. La primera
  instalación requiere consola del U-Boot original, copias del propio equipo
  y cambio de su entorno de arranque. **No usar el actualizador web Tenda ni
  escribir este archivo desde offset cero.**
- `hg1-sysupgrade.bin`: para equipos que YA usan el mapa v2. Comprueba placa,
  geometría, protecciones y hashes; escribe desde RAM y relee cada componente.
  Conserva el overlay completo; `-n` lo reinicia después de verificar la imagen.
- No hay una segunda ranura: un corte durante la actualización puede exigir
  recuperación por consola. Los paquetes no contienen el bootloader.

El sistema informa si la configuración está realmente en JFFS2 escribible;
si falla el montaje conserva el fallback temporal de OpenWrt. Las instrucciones
con tamaños y CRC exactos se generan junto a los binarios. Una firma Git
verificada no es una firma de firmware para el bootloader.

## Verificación local

Compilación completa, comprobación de integridad posterior y validación de
paquetes: **PASS**. Kernel **1.377.110 B**, rootfs **2.831.674 B**,
sysupgrade **4.219.135 B**, migración **7.905.280 B**.

Pasan **81 pruebas del port** y **116 comprobaciones de Mongoose**. El control
óptico se prueba con **3.396 fallos de I/O simulados**, tanto en host con
ASan/UBSan como en MIPS big endian bajo QEMU. NOR dispone de pruebas de
protocolo en ambas arquitecturas y de transporte/MMIO simulado. Se contrasta
la extracción de calibración con los FW de referencia 2021/2022/2026, sin
publicar parámetros ni identidades privadas.

QEMU estándar no implementa el TLS Lexra de la libc del target. Las pruebas
MIPS usan un entorno mínimo de llamadas al sistema: no emulan la ONT, su
libc/TLS ni los registros CP0 especiales. El kernel real sí compila con la
herramienta RLX. Los informes distinguen esas limitaciones.

También se intentó arrancar **el kernel real** en QEMU MIPS con 32 MiB.
MIPSsim llega a `prom_init` y falla al escribir en el registro RTL9602C
`0x18001300`, que no está emulado. Malta rechaza el solapamiento de su PROM
con el ELF del HG1. El BusyBox extraído del rootfs termina con `SIGILL` en
la instrucción Lexra de TLS `0x40634000`. **No se logró arrancar el firmware
completo en QEMU.** [Procedimiento y límites](overlay/tools/tenda-hg1/QEMU.md)
y [resultado con comandos y hashes](reports/qemu/qemu-firmware.json).

[Resumen actual](reports/result-summary.json), [compilación](reports/build-manifest.json),
[comprobación posterior](reports/recheck-summary.json) y [paquetes](reports/package-check.json).
Los resultados previos de red —PPPoE real local, NAT y 4.107 tramas VLAN por
sentido— están en [la entrega v1](reports/previous-v1-20261112/). No se repitieron:
esta revisión no modifica el datapath. La prueba nft bridge seguía pendiente
en ese host por falta de soporte; la imagen incluye el módulo necesario.

## Reconstruir

```sh
gh repo clone SkateWarp/tenda-hg1-openwrt
cd tenda-hg1-openwrt
python3 prepare.py ~/hg1-build
cd ~/hg1-build
python3 tools/tenda-hg1/build.py build --jobs 12
python3 tools/tenda-hg1/build.py check
python3 tools/tenda-hg1/check_package.py
python3 tools/tenda-hg1/stock_install_notes.py
```

`prepare.py` exige un destino nuevo y aplica el overlay comprobado sobre el
commit upstream fijado. Se necesita Linux con los prerrequisitos de OpenWrt.
La receta no necesita los dumps privados para producir las imágenes. Claves
APK y metadatos locales pueden cambiar los hashes: no se promete reproducción
binaria idéntica entre hosts. `artifacts/hg1/` contiene los resultados.

## Código y procedencia

- [Óptica, flash, persistencia y límites de instalación](overlay/tools/tenda-hg1/OPTICS-PERSISTENCE.md).
- [Guía del port](overlay/tools/tenda-hg1/README.md).
- [PPPoE, VLAN y L34](overlay/tools/tenda-hg1/DATAPATH.md).
- [Linux 6.18.63](overlay/tools/tenda-hg1/KERNEL-6.18.63.md).
- [Procedencia de esta revisión](overlay/tools/tenda-hg1/reports/optics-persistence-provenance.json).

Fuentes: [OpenXpon](https://github.com/alphaonex86/openwrt), los FW HG1 locales
y sus auditorías independientes. [Galachip](https://github.com/AliLostInTheDark/openwrt-galachip),
[Airoha OpenWrt](https://sirherobrine23.com.br/airoha/openwrt),
[kernel Airoha](https://sirherobrine23.com.br/airoha/kernel) y
[PONWRT](https://github.com/pbs05/ponwrt) sirven de referencia y usan otras
arquitecturas. Se conservan licencias y atribuciones por archivo.

No se distribuyen calibración individual, dumps, contraseñas, claves GPON ni
claves privadas. Las auditorías históricas de `overlay/tools/tenda-hg1/reports/`
conservan su alcance original; los informes de esta revisión están en `reports/`.
