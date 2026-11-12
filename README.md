# Tenda HG1 — OpenWrt

Port experimental para Tenda HG1, RTL9602C/RLX5281, 32 MiB de RAM y NOR de
8 MiB. Base OpenXpon fijada en `17e9e8348e529798e09430a290796ec37ebb1290`,
con Linux **6.18.63**. Este repositorio privado conserva los cambios propios
con commits firmados y una receta para reconstruir el árbol completo.

Incluye PPPoE como router con LAN privada, DHCP, routing, NAT y firewall;
IPoE/DHCP; IPv6; modo passthrough de VLAN de servicio entre GPON y Ethernet;
y selección de procesamiento normal, aceleración por software o L34 hardware.
La interfaz Mongoose permite configurar modo, VLAN WAN, MTU y credenciales.

**El equipo no está conectado y el port no está validado en hardware.**
La óptica permanece inhibida mientras falta validar el adaptador RTL8290B y
el control independiente del transmisor. El modo L34 es experimental y está
desactivado por defecto. Las pruebas locales no acreditan O5/OMCI, Internet,
rendimiento ni transparencia física del switch. Half bridge no está
implementado como modo de producto en esta entrega.

El diseño `hg1-stock-single-v1` reserva `0x76000..0x280000` para kernel y
`0x280000..0x800000` para rootfs. Conserva el bootloader original, pero
**requiere una migración pendiente de validar desde el mapa A/B original**.
La imagen de evaluación expone flash de solo lectura y usa configuración
temporal en RAM. Sus componentes no son un sysupgrade instalable. Una firma
verificada del commit Git no es una firma de firmware para el bootloader.

## Resultado local del 12 de noviembre de 2026

Compilación completa y segunda comprobación de integridad: **PASS**.
El kernel ocupa **1.323.741 bytes** de 2.138.112; el rootfs ocupa
**2.828.338 bytes** de 5.767.168 en el mapa de una sola ranura.
Los márgenes corresponden a ese mapa; no prueban compatibilidad con A/B.

Pasan 66 pruebas del port, 100 comprobaciones de la interfaz web y
12 comprobaciones de red en el host. El laboratorio conserva las
4.107 tramas de cada dirección sin pérdidas ni cambios. La protección de
acceso local desde GPON queda sin ejecutar en el host por falta de nft bridge.
Las 10 pruebas del manifiesto se repitieron después del último ajuste de
empaquetado. La reconstrucción desde una descarga nueva comprueba
147 archivos del overlay, 9 retiradas y 673 entradas de fuentes sin diferencias.

Los resultados y hashes exactos están en
[el resumen](reports/result-summary.json),
[el manifiesto de compilación](reports/build-manifest.json) y
[la segunda verificación](reports/recheck-summary.json).
**PASS describe estas comprobaciones locales, no la validación física del HG1.**

## Reconstruir

En Linux, con los prerrequisitos de compilación de OpenWrt:

```sh
gh repo clone SkateWarp/tenda-hg1-openwrt
cd tenda-hg1-openwrt
python3 prepare.py ~/hg1-build
cd ~/hg1-build
python3 tools/tenda-hg1/build.py build --jobs 12
python3 tools/tenda-hg1/build.py check
```

`prepare.py` exige que el destino no exista. Descarga la revisión fijada y
aplica `overlay/`, comprobado contra `source-manifest.json`. Los parches
sustituidos por correcciones incorporadas en 6.18.63 se retiran según ese
manifiesto. `upstream.lock.json` fija también el hash del kernel.

`build.py` usa las configuraciones HG1 guardadas, compila y comprueba el
contenido de kernel, DTB y rootfs, dependencias, tamaños, fuentes preparadas
y hashes. Guarda resultados en `artifacts/hg1/`. Repetir la construcción
no requiere dumps privados. Las claves APK locales y el entorno pueden
cambiar el hash de los binarios; no se promete identidad binaria entre hosts.

## Código, pruebas y límites

- [Guía del port](overlay/tools/tenda-hg1/README.md).
- [PPPoE, VLAN, L34 y evidencia del switch](overlay/tools/tenda-hg1/DATAPATH.md).
- [Adaptación a Linux 6.18.63](overlay/tools/tenda-hg1/KERNEL-6.18.63.md).
- [Auditoría óptica previa](overlay/tools/tenda-hg1/OPTICS-AUDIT.md).
- [Resultados de esta entrega](reports/). Cada informe declara su alcance.

El laboratorio de red ejecuta PPPoE real sobre VLAN20 en espacios Linux
locales, comprueba NAT, DHCP, firewall, MTU, TCP, UDP y reconexión, y compara
4.107 tramas por dirección. El host WSL carece de nft bridge: esa comprobación
se registra como no ejecutada. La imagen incluye ese soporte.

Las pruebas MIPS ejecutan el código común de aceleración con un pequeño
entorno de llamadas al sistema: QEMU estándar no implementa el TLS Lexra
de la libc del target. No emulan la ONT ni prueban ese ABI. El modelo de MMIO
comprueba escrituras, límites de espera y restauración; tampoco simula el ASIC.

Los informes en `overlay/tools/tenda-hg1/reports/` son evidencia histórica,
conservada para trazabilidad. Sus tamaños y hashes no corresponden por ello
a la imagen de esta entrega. Los informes actuales están en `reports/`.

## Fuentes y procedencia

- [OpenXpon / RTL9602C](https://github.com/alphaonex86/openwrt).
- [Galachip](https://github.com/AliLostInTheDark/openwrt-galachip), otra arquitectura.
- [Airoha OpenWrt](https://sirherobrine23.com.br/airoha/openwrt) y
  [kernel](https://sirherobrine23.com.br/airoha/kernel), otra arquitectura.
- [PONWRT](https://github.com/pbs05/ponwrt), otra arquitectura.
- Archivo local `outputs.zip`, trabajo ODI PPPoE/half bridge, usado como
  referencia sin aplicar automáticamente sus parches al HG1.
- Firmware HG1 V26 archivado: hechos de registros y funciones contrastados
  con el análisis local; identidades y límites documentados, sin distribuir
  dumps, calibración individual, claves GPON o contraseñas PPPoE.

Las licencias y atribuciones originales de cada archivo se conservan.
`LICENSE` contiene GPLv2; las cabeceras de cada componente precisan su licencia.
