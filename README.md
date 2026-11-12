# Tenda HG1 — OpenWrt

Port local experimental para Tenda HG1 con RTL9602C/RLX5281, 32 MiB de RAM y 8 MiB de NOR.

Objetivos: PPPoE como router con routing, NAT y firewall; DHCP/IPoE; IPv6;
passthrough de las VLAN de servicio entre GPON y Ethernet; aceleración por
software y por el motor L34 del RTL9602C. Half bridge es secundario.

**Trabajo en curso. Este repositorio no acredita funcionamiento físico en el HG1.**
El equipo no está conectado. La inicialización óptica sigue sujeta a la
validación del control independiente del transmisor. No se ha flasheado nada.

El código se distribuye como una capa de archivos sobre una revisión fija de
[OpenXpon](https://github.com/alphaonex86/openwrt). `upstream.lock.json` identifica
esa revisión y la fuente del kernel. El historial de este repositorio contiene
los cambios propios, firmados, sin importar el historial completo de terceros.

No contiene claves GPON, contraseñas PPPoE, calibración individual, dumps de
flash ni código propietario del SDK. Los informes de ingeniería inversa
registran hechos del hardware, identidades de archivos y límites de validación.

El perfil conserva el bootloader original y prepara un diseño de una sola
imagen: kernel en `0x76000`, raíz en `0x280000`, final en `0x800000`.
Este diseño **requiere una migración pendiente de validar** y no corresponde a
las particiones A/B originales. La imagen de validación usa flash de solo
lectura y configuración temporal en RAM. No incluye un sysupgrade instalable.

## Referencias

- [OpenXpon / RTL9602C](https://github.com/alphaonex86/openwrt).
- [Galachip](https://github.com/AliLostInTheDark/openwrt-galachip), arquitectura distinta.
- [Airoha OpenWrt](https://sirherobrine23.com.br/airoha/openwrt) y
  [kernel](https://sirherobrine23.com.br/airoha/kernel), arquitectura distinta.
- [PONWRT](https://github.com/pbs05/ponwrt), arquitectura distinta.
- Archivo local `outputs.zip`: trabajo ODI PPPoE/half bridge, usado como referencia,
  sin aplicar automáticamente sus parches a la placa HG1.

Los resultados de compilación y pruebas se incorporarán con su alcance real;
una prueba de Linux en espacios de red o una emulación MIPS no mide el ASIC.
