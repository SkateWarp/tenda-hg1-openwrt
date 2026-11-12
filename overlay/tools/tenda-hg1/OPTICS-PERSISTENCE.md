# HG1: control óptico, persistencia e instalación

Esta revisión incorpora un controlador de la calibración RTL8290B por unidad,
una partición JFFS2 para la configuración y paquetes de migración/actualización.
Es una imagen candidata para probar en el HG1. No hay un HG1 conectado: no se
ha demostrado arranque, O5/OMCI, potencia óptica, persistencia tras reinicios,
ni estabilidad o velocidad real de PPPoE/NAT/L34. No se sustituye el bootloader.

## Óptica

`luna_hg1_optics.inc` es el único responsable de los registros ópticos del HG1,
bajo `bosa_lock`. Consume la misma secuencia portable que las pruebas de host;
`sync_optics.py --check` exige copias idénticas en kernel y provisionador.
La calibración de `config/rtl8290b.data` se extrae de la flash de ESA unidad,
validando el contenedor JFFS2 y los campos consumidos. Se exporta únicamente
el prefijo de 1.566 bytes a un archivo privado en `/var/run`; no se graba
calibración de otro equipo ni se incluyen sus parámetros en el firmware.

El arranque mantiene GPON/TX detenidos hasta cargar identidad y perfil digital.
Después se comprueban chip/revisión, reset, A0/A2/A4, APC, VMPD, APD, RX/TX,
parámetros de usuario y límites de temperatura/tensión. Solo el éxito completo
permite habilitar ranging. FSU puede necesitar ráfagas GPON, por lo que su
comprobación continúa después de habilitar el MAC: se limita a 30 segundos
continuos en O5. Estar sin fibra en O1 no se considera fallo de FSU.

La supervisión usa la cadencia FSU del archivo, DDMI cada tres segundos tras
cada ciclo y revisión de asignaciones upstream cada cinco segundos cuando
la política de fábrica la requiere. Los eventos térmicos del RTL8290B se
consultan cada 100 ms, bajo el mismo bloqueo que DDMI; una adquisición larga
puede retrasar ese intervalo. Es **supervisión por sondeo**, no una IRQ GPIO
implementada: el proveedor GPIO Luna todavía no tiene dominio de interrupciones.
Los controles de captura genéricos y el servo de otros modelos no acceden al
hardware del HG1 durante este servicio. La captura usa los 32 pares de palabras,
el agrupamiento y el umbral de la rutina stock; no inventa identificadores T-CONT.

Un fallo de I/O o calibración detiene ranging y solicita TXDIS/potencia apagada.
La tentativa queda bloqueada hasta reiniciar. Los GPIO usan los niveles y pines
observados en los FW de referencia; su lectura NO acredita silencio óptico.
El arranque original cambia el control de TXDIS dentro del chip. Confirmar las
formas de onda, polaridad y potencia exige el equipo y medición física.

`/proc/hg1_optics` contiene solamente estado y mediciones almacenadas; leerlo
no consulta registros. Cada canal caduca a los 15 segundos. Temperatura, VCC,
bias y potencias conservan sus unidades stock; la interfaz omite canales
sin muestra, antiguos o con fallo. Los datos no acreditan registro en una OLT.
`/proc/gpon_health` informa por separado estado ONU/LOS/activación.

Inicio automático: `/etc/init.d/gpon_provision`, con opción
`gpon.optical.enabled=0` para deshabilitarlo antes del próximo arranque.
`echo stop > /sys/module/luna_gpon/parameters/hg1_optics` detiene el controlador.
Un reload sano es idempotente; el cambio de identidad activa se rechaza.
No se ofrece recarga en caliente de las tablas ni parámetros de un modelo ajeno.

## Flash y configuración

Mapa `hg1-stock-single-v2`, 8 MiB:

| Región | Inicio | Tamaño | Uso |
|---|---:|---:|---|
| boot | 0x000000 | 0x040000 | Bootloader original, solo lectura |
| env | 0x040000 | 0x002000 | Entorno original, solo lectura en Linux |
| env2 | 0x042000 | 0x002000 | Entorno redundante, solo lectura en Linux |
| config | 0x044000 | 0x032000 | Identidad/calibración de fábrica, solo lectura |
| k0 | 0x076000 | 0x20a000 | Kernel |
| r0 | 0x280000 | 0x480000 | SquashFS, raíz MTD 5 |
| rootfs_data | 0x700000 | 0x100000 | JFFS2/overlay persistente, MTD 6 |

El controlador identifica `68 40 17` y contrasta SFDP para BY25Q64AS o ES.
Comprueba protección BP/CMP/suspensión, límites de 8 MiB y exclusión física
`0..0x76000`; no escribe registros de estado para quitar protecciones.
Usa páginas de 256 bytes y borrado de 4 KiB, WEL, esperas limitadas y lectura
PIO posterior de cada página/sector. Conserva SFCR/SFCR2 heredados; la frecuencia
real del bus y los márgenes de temporización quedan pendientes de medir.
Tras perder el estado del transporte rechaza también lecturas del aperture.
El acceso PIO conserva/restaura BPCTL de Lexra y el estado de interrupciones;
no mantiene IRQ desactivadas durante la espera completa de borrado/programación.

`fstools` inicializa JFFS2 con el marcador de primer arranque. El modo temporal
en RAM permanece como fallback ante fallo de montaje/flash. La interfaz muestra
si `/dev/mtdblock6` está realmente montado JFFS2 y escribible: compilar soporte
no significa que ese volumen ya haya sido probado en una ONT.

La actualización normal conserva TODO el overlay existente. `sysupgrade -n`
lo borra al terminar y repone el marcador de primer arranque. No hay segunda
ranura de recuperación: un corte durante la escritura puede requerir reinstalar
por consola del bootloader. El bootloader y los datos de fábrica quedan fuera
de ambos paquetes, pero eso no convierte una actualización de una sola ranura
en una operación atómica.

## Paquetes y pruebas

`hg1-sysupgrade.bin` es un tar con metadatos OpenWrt y hashes de kernel/rootfs,
aceptado solo cuando el equipo ya usa el mapa v2 completo y escribible.
`hg1-stock-migration.bin` cubre exclusivamente `0x76000..0x800000`.
No es una imagen para escribir desde cero ni para subir a la web Tenda.
La primera migración requiere la consola del U-Boot original y ajustar su entorno.
Las instrucciones y CRC exactos se generan junto a los binarios verificados.

El actualizador valida todos los miembros/hashes y las siete particiones antes
de escribir, opera desde RAM, escribe rootfs antes del kernel y contrasta las
lecturas posteriores. Si falla, queda en una consola de recuperación en RAM;
no entra en el reinicio incondicional del actualizador genérico. Conservar las
copias originales fuera de la ONT es necesario para poder volver al firmware stock.

Las pruebas locales incluyen errores de I/O antes/después de escrituras ópticas,
GPIO/carga de parámetros fallidos, caducidad de muestras, FSU, captura upstream,
fallos NOR, PIO/MMIO simulado, paquetes corruptos, geometría incorrecta y fallo
de lectura posterior. Ninguna sustituye pruebas de reinicio, corte eléctrico,
transmisión óptica o rendimiento sobre el HG1.

## Referencias

- Archivos locales de Tenda 2021, 2022 y V26; el contrato algorítmico es V26.
  Las diferencias entre versiones siguen documentadas en `OPTICS-AUDIT.md`.
- Implementación independiente `rtl9602c-linux/src/drivers/mfd/rtl8290b-startup.c`
  y sus auditorías de ciclo de vida, obtenidas de las referencias originales.
- Contratos de B1 y fuente NOR independiente en `zrvboot-repo`; se reutiliza
  evidencia/código GPL de protocolo. **No se incorpora ni instala ZRVBoot.**
- [Fstools y arranque de OpenWrt](https://openwrt.org/docs/techref/preinit_mount).
- [Actualización de OpenWrt](https://openwrt.org/docs/techref/sysupgrade).
- [BY25Q64AS](https://byte-semi.com/download/SPI_NOR_Flash/BY25Q64AS.pdf) y
  [BY25Q64ES](https://www.byte-semi.com/download/SPI_NOR_Flash/BY25Q64ES.pdf).
