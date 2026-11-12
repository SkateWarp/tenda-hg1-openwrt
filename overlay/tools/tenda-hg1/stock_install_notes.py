#!/usr/bin/env python3
"""Generate reviewable stock-U-Boot instructions; never contact a device."""
from pathlib import Path
import json
from check_package import inspect,OUT
r=inspect()
if r['status']!='PASS':raise SystemExit('Package validation failed')
crc=r['factory_crc32'];size=r['artifacts']['hg1-stock-migration.bin']['bytes']
text=f'''Tenda HG1 — migración candidata con el U-Boot ORIGINAL

No se ha ejecutado en una ONT. Comprobar primero la consola, el modelo y las
copias de seguridad del propio equipo. No usar esta imagen en la web Tenda.
No escribir desde offset cero. El archivo cubre 0x76000..0x800000 y tiene
{size} bytes (0x{size:x}); CRC32 {crc}.
SHA256: {r['artifacts']['hg1-stock-migration.bin']['sha256']}

El bootloader B1 de referencia es U-Boot 2011.12.NA-svn198 (May 28 2021).
SHA256 del mtd0 archivado de referencia:
8c8aacb9c49a4e98cfbc2ec587455743611ee3ee561d9780b0eda0653aea4e85
Una revisión diferente exige revisar sus comandos/mapa antes de usar esta receta.

1. Guardar fuera del HG1 un volcado completo de sus 8 MiB y, por separado,
   boot, env, env2 y config. Guardar printenv. Deben ser de ESA unidad.
   Mantener una consola serie funcional para recuperación. No interrumpir energía.
2. Servir hg1-stock-migration.bin por TFTP en una red Ethernet local aislada.
   Interrumpir el arranque de U-Boot. Ajustar ipaddr/serverip para esa red;
   no se incluyen direcciones de un operador ni credenciales en este archivo.
3. Cargar la imagen, comprobar longitud y CRC ANTES de borrar:

   sf probe 0
   tftpboot 80800000 hg1-stock-migration.bin
   printenv filesize
   crc32 80800000 {size:x}

   filesize debe ser {size:x}; CRC debe ser {crc}. Si no coincide, detenerse.
   Comprobar también el SHA256 en el PC. La consola stock usa números hexadecimales.
4. Solo con esos resultados correctos, ejecutar UNA línea por vez y comprobar
   éxito de cada comando. Boot/env/config quedan fuera del rango:

   sf erase 76000 {size:x}
   sf write 80800000 76000 {size:x}
   sf read 80800000 76000 {size:x}
   crc32 80800000 {size:x}

   La lectura posterior debe dar exactamente {crc}. Si falla, NO cambiar el
   entorno ni reiniciar: volver a cargar/verificar la imagen y recuperar por
   consola. La migración sobrescribe ambas imágenes antiguas y crea un solo slot.
5. Cambiar exclusivamente la política de arranque, manteniendo el binario
   original del bootloader. No ejecutar los scripts stock b0/b1 ni upimgtar:

   setenv boot_slave 0
   setenv verify y
   setenv bootargs 'console=ttyS0,115200 root=31:5 rootfstype=squashfs ro'
   setenv bootcmd 'sf probe 0 && sf read 80800000 76000 20a000 && bootm 80800000'
   saveenv
   printenv bootcmd bootargs boot_slave verify

   saveenv actualiza el entorno redundante mediante el U-Boot original. En Linux
   esos dos sectores permanecerán de solo lectura. Una firma Git verificada no
   implica una firma de arranque del firmware.
6. Probar bootcmd con la consola abierta:

   run bootcmd

   Verificar arranque Linux, siete particiones, LAN 192.168.1.1 y /overlay JFFS2
   escribible. Establecer contraseña root con passwd antes de usar la web.
   Los canales ópticos y /proc/gpon_health deben mostrar su estado real.
   Configurar PPPoE/DHCP y VLAN del servicio en la web. No se incluyen credenciales.
7. Guardar un cambio, reiniciar y confirmar persistencia. Después validar O5,
   OMCI, routing/NAT, passthrough y aceleración en condiciones controladas.
   Si falla el montaje persistente, la interfaz lo muestra: no darlo por estable.

Actualizaciones posteriores en el mapa v2:
   sysupgrade -T /tmp/hg1-sysupgrade.bin
   sysupgrade /tmp/hg1-sysupgrade.bin

Conservan el overlay completo. -n lo borra después de verificar ambos componentes.
Nunca usar -F para saltar las comprobaciones de placa/mapa. Un corte eléctrico
durante una actualización de un único slot puede exigir recuperación por U-Boot.
'''
(OUT/'INSTALACION-UBOOT-ORIGINAL.txt').write_text(text)
print('Generated reviewed-address installation notes; no device accessed.')
