# Red modular del Tenda HG1

El perfil dedicado conserva IPv6, el puente Ethernet y AF_PACKET como módulos
para desplazar su código del banco de kernel de 1280 KiB al banco SquashFS.
La configuración final y los binarios medidos son la evidencia de tamaño;
esta decisión por sí sola no demuestra que la imagen quepa o arranque.

## Integración

`package/kernel/linux/modules/hg1-network.mk` usa el árbol normal del kernel.
Incluye `ipv6.ko`, `bridge.ko`, `af_packet.ko` y, cuando son módulos,
`libsha1.ko`, `llc.ko` y `stp.ko`. La instalación exige que IPV6, BRIDGE y
PACKET sean `m`.

El símbolo oculto `KERNEL_IPV6` es tristate y toma `m` cuando se seleccionan
el perfil HG1 y este paquete. Los demás perfiles conservan el valor derivado
de `IPV6`. El espacio de usuario mantiene `CONFIG_IPV6=y`.
Este ajuste es necesario: la mezcla `kconfig.pl m+` preserva un `y` anterior
sobre el `m` solicitado por un paquete. El script de compilación exige una
configuración con sólo el HG1 seleccionado, pues OpenWrt comparte un kernel
entre las imágenes del mismo target/subtarget.

`nf-reject6` y `nft-fib` declaran la dependencia condicional de este paquete:
sus módulos IPv6 usan símbolos de `ipv6.ko`. El inspector del rootfs comprueba
la clausura de dependencias de todos los módulos incluidos, además del
formato ELF, arquitectura y versión del kernel.

## Carga y código incorporado

DHCP y el descubrimiento PPPoE necesitan AF_PACKET. El cargador inicial de
procd lo carga antes de preinit y del inicio de netifd. La prioridad AUTOLOAD
08 y su indicador de arranque generan `modules.d` y
`modules-boot.d`. El cargador estándar resuelve las dependencias; también se
ejecuta desde el servicio boot, antes de netifd (START=20). No hay un bucle
propio de insmod ni un segundo servicio de red.

`VLAN_8021Q=y` permanece incorporado: `gpon_edge.o` y `rtl9602c_eth.o` llaman
directamente a funciones VLAN. La infraestructura GPON/Ethernet también
permanece incorporada porque comparte inicialización del PBO. Su auditoría
no encontró referencias directas a las implementaciones IPv6/bridge/LLC/STP.
La dependencia Kconfig `IPV6 || IPV6=n` exige modularizar BRIDGE con IPv6.

`CONFIG_PACKET=m` se fija en el fragmento HG1 y en el paquete. No existe un
`KERNEL_PACKET` que lo sobrescriba. AF_PACKET no elimina la capa Ethernet:
es la familia de sockets que usan el cliente DHCP y el descubrimiento PPPoE.
`af_packet` figura en el autoload de arranque; procd invoca el cargador de
`modules-boot.d` antes de `preinit()`. La prueba Kconfig conserva GPON,
Ethernet y VLAN incorporados y PPP/PPPoE como módulos. El único símbolo global
del objeto AF_PACKET anterior, `fanout_mutex`, solo tiene consumidores en
PACKET_DIAG, desactivado. La auditoría estática no sustituye una prueba de
DHCP/PPPoE en hardware: si falla la carga del módulo, esos clientes no podrán
abrir sus sockets de descubrimiento.

## Evidencia y límites

`reports/modular-network-staging-tests.json` registra ocho comprobaciones
locales de Kconfig, de las mezclas reales del repositorio y de las referencias
de GPON/Ethernet. `reports/modular-network-dependencies.json`, cuando se
regenera tras compilar, documenta las dependencias de los módulos construidos.
`reports/packet-module-staging-tests.json` registra las mezclas para PACKET,
su configuración de arranque y la prueba `olddefconfig` realizada sobre una
copia temporal de la configuración de pass4. El objeto AF_PACKET de esa
compilación sumaba 32.380 bytes de texto/datos/BSS; no es una estimación del
ahorro LZMA ni demuestra que el kernel final quepa.
El resultado final de `inspect_rootfs.py` comprueba los módulos realmente
incluidos en el SquashFS; `bank-fit.json` mide ambos componentes completos.

Mover código al rootfs no elimina su consumo de RAM: se carga durante el
arranque y añade metadatos de módulos. La carga en hardware, el funcionamiento
de IPv6/bridge/Ethernet y el consumo de memoria siguen sin probarse. El perfil
retira apk, uclient y las bibliotecas mbedTLS/libustream para recuperar espacio
en SquashFS. Mongoose conserva su TLS integrado y su soporte IPv6.
