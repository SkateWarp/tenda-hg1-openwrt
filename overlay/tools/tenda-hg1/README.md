# Tenda HG1: OpenWrt local de evaluación — 2026-11-12

Base fijada: OpenXpon (`alphaonex86/openwrt`), commit
`17e9e8348e529798e09430a290796ec37ebb1290`, Linux **6.18.63**,
target `realtek-luna/taroko`, MIPS big endian con las correcciones RLX.
El HG1 tiene 32 MiB de RAM y NOR de 8 MiB. Se conserva el bootloader original.

Esta entrega prepara y comprueba componentes localmente. El equipo no está
conectado. No acredita arranque, O5/OMCI, acceso a Internet, transparencia
física de VLAN ni rendimiento del ASIC. La activación óptica sigue inhibida:
el adaptador físico RTL8290B y el control independiente del transmisor
requieren validación. El análisis del firmware encontró que la secuencia
óptica puede desactivar el control TXDIS; leer un GPIO no demuestra inhibición.

## Funciones integradas

- Router PPPoE con LAN privada, DHCP, routing, NAT, firewall4, MTU y VLAN WAN;
  IPv6 con delegación automática. IPoE/DHCP dispone de interfaz DHCPv6 propia.
- Passthrough entre GPON y Ethernet sin lista de VLAN: puente sin filtrado,
  DHCP/RA locales desactivados, protección de administración desde GPON,
  modo del switch para conservar etiquetas, PCP/DEI y multicast.
- Selección de procesamiento normal, flow offload por software o L34 del
  RTL9602C. La aceleración hardware se compila, pero queda desactivada por
  defecto y etiquetada como experimental. No hay medidas de rendimiento HG1.
- Interfaz Mongoose 7.23 con backend OpenWrt propio, sin SDK/uClibc del stock.
  Los cambios de modo restauran configuración, driver y protección anterior
  si falla la aplicación; si falla la restauración, dejan la red detenida.

[DATAPATH.md](DATAPATH.md) documenta los cambios del driver, evidencia de RE,
pruebas y límites, incluido el discriminador remoto de 16 bits del ASIC.
Los VLAN transportables son los servicios que la OLT entrega a los GEM de
esta ONU. Half bridge no es un modo de producto implementado en esta entrega.

La imagen mantiene flash de solo lectura (`mtd-rom`) y configuración en RAM.
Las credenciales se establecen localmente y se pierden al reiniciar. No se
incluyen contraseñas, claves GPON, calibración individual, dumps ni claves
privadas. Mongoose exige una contraseña válida de `/etc/shadow`.

## Diseño de una sola imagen

| Partición | Inicio | Capacidad |
|---|---:|---:|
| Kernel `k0` | `0x076000` | `0x20a000` = 2.138.112 B |
| Rootfs `r0` | `0x280000` | `0x580000` = 5.767.168 B |

El final es `0x800000`. Bootloader, entornos y configuración de fábrica
conservan sus posiciones. **Este diseño no coincide con el A/B original y
su migración aún no está validada.** No se genera un sysupgrade instalable ni
un paquete firmado para el bootloader. No escribir estos componentes sobre
el mapa A/B. Las firmas verificadas de los commits Git son independientes
de cualquier firma que pueda exigir un bootloader.

## Reconstrucción y comprobación

Desde la raíz del checkout dedicado y con los prerrequisitos de OpenWrt:

```sh
python3 tools/tenda-hg1/build.py build --jobs 12
python3 tools/tenda-hg1/build.py check
```

`build.py` reemplaza intencionadamente `.config` y `env/kernel-config` con
los perfiles guardados en `configs/`. Descarga dependencias verificadas por
los hashes del fork; no requiere los dumps privados. Los logs y componentes
están en `artifacts/hg1/`.

`build-manifest.json` exige compilación terminada, fuentes sin cambios durante
el proceso, copia preparada del código coincidente, uImage/LZMA/SquashFS
válidos, DTB, configuración efectiva y dependencias del rootfs. Registra
hashes de fuentes y binarios. `check` rechaza un manifiesto incompleto o
archivos alterados y escribe un informe separado. `PASS` acredita ese alcance
local; nunca convierte el resultado en un firmware validado en hardware.

Las dependencias IPv6, bridge y af_packet son módulos cargados antes de
netifd. El módulo nft bridge protege la administración en passthrough.
El kernel pequeño usa optimización global por tamaño, conservando las
optimizaciones de rendimiento del driver (`HG1_SMALL_KERNEL=n`).
No se incluye un gestor de paquetes ejecutable, Wi-Fi, CWMP o telnet.

## Pruebas

```sh
python3 -m unittest discover -s tools/tenda-hg1 -p 'test_*.py' -v
python3 package/network/services/ont-mongoose/tests/test_port.py
shellcheck package/utils/tenda-hg1-port-policy/files/hg1-network
```

Los tests del flujo compilan el código común real con ASan/UBSan y como MIPS
big endian bajo QEMU. Los tests del aplicador de políticas inyectan fallos
en adaptadores de servicios temporales y comprueban orden y restauración.
Los tests Mongoose usan un binario host y servicios simulados.

`network_lab.py` requiere root y crea espacios de red, montaje y PID aislados
antes de modificar nada. Negocia PPPoE sobre VLAN20 con un concentrador local,
comprueba DHCP, NAT, firewall, MTU, TCP, UDP y reconexión. Compara 4.107 tramas
por dirección en un puente Linux. Estas pruebas ejecutan la pila del host,
no el kernel de la imagen ni el ASIC. Si el host no tiene nft bridge, informa
que la comprobación de esa protección no pudo ejecutarse; no la cuenta como
aprobada. En WSL se ejecuta expresamente dentro de la distribución de prueba.

## Evidencia previa

Los documentos [UPDATE-2026-11-01.md](UPDATE-2026-11-01.md),
[OPTICS-AUDIT.md](OPTICS-AUDIT.md), [GPON-PROFILE.md](GPON-PROFILE.md),
[CALIBRATION-PORT.md](CALIBRATION-PORT.md), [KERNEL-REVIEW.md](KERNEL-REVIEW.md)
y `reports/` conservan auditorías históricas. Sus tamaños, hashes,
configuraciones A/B y estados de compilación no describen automáticamente
esta variante. Los resultados actuales están en `artifacts/hg1/` y en los
informes de la entrega privada. Las auditorías con dumps deben recibir los
archivos locales correspondientes; no se distribuyen esos datos.
