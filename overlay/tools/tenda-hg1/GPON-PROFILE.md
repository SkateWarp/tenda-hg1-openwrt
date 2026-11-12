# HG1: identidad y perfil receptor GPON derivados de los tres dumps

La adaptación distingue dos resultados: los tres rootfs aportan evidencia
del mismo contrato de identidad en userspace; el constructor del kernel de
2026 aporta una receta concreta de campos del receptor. No se ha demostrado
que los kernels de 2021 y 2022 ejecuten ese mismo constructor, ni que los tres
firmwares tengan un inventario OMCI o un controlador óptico intercambiable.
Todo lo descrito aquí se obtuvo offline. No se ejecutaron programas de los
dumps ni se accedió a una ONT.

## Matriz de evidencia reproducible

`audit_gpon_dumps.py` compara los archivos originales sin modificarlos y
guarda tamaño y SHA-256 de cada uno en
`reports/gpon-dump-comparison.json`. Las 18 comprobaciones pasan con las
copias archivadas de 2021, 2022 y 2026. Los únicos valores XML que exporta
son cinco campos públicos numéricos, enumerados en el propio script. No
exporta serial, contraseñas, LOID, MAC, certificados ni calibraciones.

| Evidencia | 2021 / 2022 | 2026 | Consecuencia para el port |
|---|---|---|---|
| `etc/runomci.sh` | Idénticos: 6488 B, SHA-256 `4395a9ffb2746f49dfbf6e3a74ddde6e05356f378025c43c906ac18c5a838c7a` | 6515 B, SHA-256 `dacaab455447573cc500b3fcc6be7be34b472ca8cb32cc67e166142a8171d01c`; añade `killall -9 omci_app`, `sleep 1` y cambia una sangría | Las lecturas MIB y argumentos de identidad son iguales; no portar el reinicio de un daemon propietario inexistente |
| `etc/scripts/insert_europa.sh` | Idéntico en los tres dumps | Idéntico | I2C 1, IRQ GPIO 29, TXDIS GPIO 13, TXPWR GPIO 0; compartir cableado no demuestra igual óptica o revisión de placa |
| `etc/insdrv.sh` | Idéntico en los tres dumps | Idéntico | `PON_MODE=1` carga `omcidrv`; ruta RG disponible. No aporta un mapa físico de UNI |
| `etc/omci_mib.cfg` y `etc/omci_custom_opt.conf` | Idénticos en los tres dumps | Idénticos | Hay 64 overrides ME 277 (`0xff00..0xff3f`) y máscaras de opciones opacas; no equivalen a 64 puertos ni prueban una plantilla OMCI completa |
| `etc/runsdk.sh` | Idéntico; arranque GPON y `pondetect` sin la selección nueva de óptica | Identifica 101/RTL8290B, 204/GN25L95 y 301/UX3320; usa `bobflag` para decidir `pondetect` | La adaptación RTL8290B requiere identificación positiva; no extender sus coeficientes a GN25L95/UX3320 |
| `etc/pondetect_judge.sh` | Ausente | Presente, con ramas para las tres familias | No basta el nombre comercial HG1 para escoger parámetros de una familia |
| `etc/init.d/rc3` | Idéntico | Añade `rtkbosa.sh`, `pondetect_judge.sh` y persistencia de versión | Los pasos de escritura del stock no se trasladan a este port con MTD de solo lectura |
| XML público por defecto | `PON_MODE=1`, `DUAL_MGMT_MODE=1`, `OMCI_CUSTOM_BDP=136`, `OMCI_CUSTOM_ME=524288` | Los mismos valores | Son valores por defecto archivados, no prueba del estado efectivo de una unidad |
| `DEVICE_TYPE` | `config_default.xml=0`; `factory_default.xml=1` | El mismo desacuerdo | No fijar bridge/router/VEIP sin resolver precedencia y configuración efectiva |
| `omci_app`, `omcidrv.ko`, `pf_rg.ko` | Las huellas binarias difieren entre 2021 y 2022 | También difieren de ambas | Scripts coincidentes no prueban equivalencia de los binarios ni de todas las ME |

Los campos de identidad se leen en las líneas 215–220 de `runomci.sh` en
los tres dumps: `GPON_SN`, `GPON_PLOAM_PASSWD`, `LOID`, `LOID_OLD`,
`LOID_PASSWD` y `LOID_PASSWD_OLD`. El serial siempre se pasa mediante `-s`;
los demás se pasan mediante `-p`, `-l` y `-w` cuando el script encuentra
valores. La lógica stock puede elegir los campos LOID anteriores si el LOID
cambió. Eso describe el stock; no autoriza inventar credenciales de reserva
en el port.

La función `get_omci_dev_type` traduce 0/1/2 a bridge/router/hybrid. La
función `get_omci_dual_mgmt_mode` traduce 0/1/2/3 a disable/enable_wq/
enable_bc_mc/enable_wq_bc_mc. El script también lee la selección de slot
VEIP y opciones particulares del fabricante. No se ha recuperado de estos
archivos un inventario físico UNI que justifique sustituir el modelo OMCI
del fork por el de otra ONT. Tampoco se copian las bibliotecas propietarias
del stock en el rootfs OpenWrt.

## Adaptación concreta bajo inhibición

El contrato HG1 mantiene inhibida la transmisión y permite preparar
identidad en memoria. En el fork, `onu_password_set` y
`onu_omci_id_param_set` ya almacenaban datos sin activar GPON. El setter
del serial sí terminaba llamando a `luna_activate_locked`; bajo `gpon_hold`
esa llamada rechazaba la activación después de haber almacenado la
identidad. El camino HG1 debe confirmar la preparación del serial sin
invocar activación, conservando validación, exclusión mutua y retirada del
estado anterior cuando corresponda. `hg1_identity_staged` significa
identidad preparada; no significa autenticación ni registro en OLT.

La inhibición se fuerza por compatibilidad de placa `tenda,hg1`, además de
los argumentos y propiedades DT. No debe depender de que una línea de
comandos conserve voluntariamente `gpon_hold=1`. Las credenciales se leen
de la configuración propia de la unidad cuando exista; nunca del informe
ni de un valor universal. Las pruebas del provisionador cubren ese
contrato por separado.

## Receta del receptor y diferencias frente al fork

El header `tenda_hg1_gpon_profile.h` contiene 24 operaciones de campo sobre
nueve registros: 288 bytes de datos. Los offsets son relativos a
`GPON_PHYS_BASE`, como esperan `gpon_rd()` y `gpon_wr()`. La receta incluye
LOS, scrambling/FEC downstream, filtros y CRC PLOAM/BWmap, PLEND, timeout
GEM, FCS, PTI Ethernet/OMCI y filtros/patrones multicast. Cada operación
preserva los bits ajenos a su máscara y necesita comprobar la lectura de
los bits escritos. No contiene seriales, contraseñas ni datos por unidad.

El fork ya fijaba `FEC_DET_THRSH=0` en su inicialización; el comentario
acerca del valor 1 se refiere a un bootloader anterior. También programa
PTI Ethernet/OMCI/TDM a `0x11`, timeout GEM a 16 y su configuración de
multicast al instalar OMCC. La adaptación no descubre una ausencia total
de esos ajustes: adelanta un estado receptor explícito y añade los campos
que no estaban programados de forma equivalente en la inicialización
temprana, como CRC PLOAM, filtros BWmap y patrones multicast.

El caller aplica la receta exclusivamente a HG1, una vez confirmado el
reset y la limpieza necesaria de inventario, con productores upstream
cerrados y antes de habilitar cualquier dueño concurrente de esos
registros. Debe mantener inhibición óptica, verificar cada readback y
fallar sin reintentar automáticamente cuando no se confirme una condición.
`hg1_rx_profile_staged` solo informa de que esos campos fueron preparados;
no certifica toda la inicialización ni la seguridad eléctrica del sistema.

La secuencia stock completa intercala trabajo upstream entre los segmentos
del receptor. El header conserva esos límites como nombres de fase, pero
el port utiliza únicamente la proyección de receptor. No se copia una
secuencia ciega que habilite transmisores. Quedan fuera la selección de
modo/relojes, reset global, inventarios completos, ajustes upstream
protegidos, AES, bancos PLOAM automáticos, GPIO e inventario OMCI. Las
rutinas existentes del fork conservan su responsabilidad sobre esas
áreas; no se declara equivalencia integral con el constructor stock.

## Prueba independiente del constructor V26

La evidencia está fijada en el proyecto local `rtl9602c-linux`, mediante
`config/gpon-constructor-lock.json`. El archivo original de kernel tiene
SHA-256 `0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d`.
El lock comprueba las regiones de instrucciones y descriptores que utiliza
`tools/gpon_constructor_audit.py`; no se incorpora ese firmware al port.

`test_gpon_profile.py` compila el header real con el compilador del host,
lo lee como datos y lo contrasta contra las instrucciones MIPS interpretadas
por ese auditor independiente. Para tres estados iniciales de registros
(`0`, `0xffffffff` y `0xa5a55a5a`), verifica las 24 escrituras, su orden,
valores, máscaras y el estado final de los nueve registros. Cada ejecución
del oráculo interpreta 294335 instrucciones y se detiene antes de la fase
de PLOAM automático. Cuatro mutaciones negativas detectan CRC deshabilitado,
una máscara demasiado amplia, timeout incorrecto y PTI reordenado.

El resultado archivado en `reports/gpon-profile-tests.json` es 7/7 PASS.
La simulación modela transporte y estados; no mide MMIO, tiempos,
calibración física, recepción óptica ni comportamiento de una OLT. No
extiende esa prueba a kernels 2021/2022 que no se han trazado aquí.

Para reproducir desde la raíz del checkout:

```sh
python3 tools/tenda-hg1/audit_gpon_dumps.py \
  --v21 '/home/anyelo/Firmware Work/FW tenda 2021' \
  --v22 /tmp/ont-tenda-fw2022-stock-rootfs \
  --v26 /tmp/ont-tenda-fw2026-stock-rootfs \
  --report tools/tenda-hg1/reports/gpon-dump-comparison.json
python3 tools/tenda-hg1/test_gpon_profile.py \
  --evidence-repo /home/anyelo/rtl9602c-linux \
  --report tools/tenda-hg1/reports/gpon-profile-tests.json
```

La compilación ordinaria del port solo necesita el header revisado, no las
copias privadas de evidencia. Las auditorías anteriores sí requieren esas
fuentes locales y fallan si faltan o no coinciden. Que estas pruebas pasen
no sustituye la compilación, la inspección de los payloads y su medida
contra los bancos actuales.
