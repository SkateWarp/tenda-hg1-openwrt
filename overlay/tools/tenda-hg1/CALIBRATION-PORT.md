> Historical offline audit. The later hardware-owner integration is documented in
> [OPTICS-PERSISTENCE.md](OPTICS-PERSISTENCE.md); these earlier guards/results are retained for provenance.

# Adaptación de calibración HG1

La implementación usa el contrato RTL8290B revisado del firmware V26 y acepta
el archivo de parámetros de la unidad histórica verificado. Mantiene separadas
la validación del archivo, la preparación digital del GPON y la ejecución de
registros ópticos. El firmware de esta entrega conserva la inhibición de TX;
el único bus del replay es memoria privada del proceso.

## Componentes y contrato

`package/utils/gpon-provision/src/hg1_optics.c` es una biblioteca portable sin
I/O. Valida los campos consumidos antes de publicar un plan, acepta archivos
de al menos 1566 bytes y no interpreta su cola. Requiere los 133 bytes A4 del
formato revisado. El iterador inicial emite 256 registros A0, 128 A2 y 133 A4;
el byte de longitud A4 no se programa como registro.

APC usa explícitamente la rama seleccionada por el archivo: pares de la LUT
térmica o códigos iniciales de 12 bits. En la rama LUT, su modo de bucle decide
si se actualizan ambos códigos, solo bias, solo modulación o ninguno. Los
campos que una rama no consume no se reinterpretan como corrientes iniciales.

FSU consume su propio target y la referencia térmica. El ajuste combina esos
datos con las corrientes medidas y la temperatura; no sustituye APC inicial.
Los valores cero conservan las constantes documentadas del algoritmo stock,
50000 y 333, con `fsu_stock_defaults_required` explícito. Estas constantes no
son calibración de otra unidad y no autorizan la transmisión. El cálculo
portable rechaza desbordamientos antes de producir una petición de DAC.
La secuencia ejecutable aplica también ese rechazo: usa un temporal de 64 bits
para `target + (temperatura - referencia) * step` y falla con `ERANGE` si el
resultado no cabe en 32 bits. Esto difiere deliberadamente del wrap del código
stock para parámetros corruptos; conserva su redondeo para entradas válidas.
La regresión cubre una saturación válida y dos desbordamientos sintéticos.

La temperatura usa 14 muestras de nueve bits, limita cada una al intervalo
233..383 y descarta las dos mayores y menores. El resultado DDM es Q8 firmado
y utiliza la fracción capturada posteriormente. VCC usa unidades de 100 µV;
bias DDM, 2 µA; TX y RX, 0,1 µW. Los cálculos reproducen el orden de redondeo
y las operaciones de palabra del contrato revisado. Los divisores nulos y
resultados de adquisición inválidos producen errores, no mediciones inventadas.

`hg1_optics_backend.c` y `hg1_optics_sequence.c` implementan la secuencia cold,
post-cold, FSU y un ciclo DDM mediante callbacks explícitos de lectura, escritura,
retardo, reloj e inhibición. La secuencia copia el archivo al crear su estado;
no hay recarga concurrente. Cada operación conserva el primer error y detiene
el intento. No intenta restaurar registros, repetir escrituras fallidas ni
liberar la inhibición. El reloj acota los sondeos y existe un límite adicional
de iteraciones. Los ticks stock se interpretan con HZ=100.

No se entrega una implementación física de esos callbacks. Tampoco se integra
el propietario de alimentación/pines/IRQ ni el supervisor periódico. El dueño
de hardware necesitaría establecer acceso exclusivo, polaridades y alimentación,
una inhibición TX independiente y la coordinación con el estado GPON antes de
aplicar una secuencia a un chip real. Los tamaños y las pruebas del replay no
establecen esos contratos.

`hg1_optics_replay.c` ofrece `hg1_optics_cold_replay()` para el verbo explícito
`rtk_factory hg1_optics_replay`. No recibe callbacks del exterior ni contiene
acceso a dispositivos. Simula identidad, estados y ADC, ejecuta la secuencia
con el archivo leído y devuelve únicamente estados, errores y conteos.
El arranque normal usa el plan y el staging bajo guardas; no ejecuta el replay.

El miembro C `ddm_valid` significa que terminó **un ciclo simulado**. La fase
inicial incluye TX/RX/bias/temperatura; VCC necesita la fase siguiente. El JSON
del comando lo presenta como `ddm_cycle_completed` y declara ese alcance.
Ni ese resultado ni `cold_configured` significan que se haya aplicado algo a
hardware, que exista una medición física o que el conjunto DDM esté completo.

## Evidencia y pruebas reproducibles

```sh
python3 tools/tenda-hg1/test_hg1_optics.py \
  --re-source /ruta/rtl9602c-linux --factory-backup /ruta/config-archivado.bin
python3 tools/tenda-hg1/test_hg1_optics_backend.py \
  --re-source /ruta/rtl9602c-linux --factory-backup /ruta/config-archivado.bin
python3 tools/tenda-hg1/compare_optics_versions.py \
  --re-source /ruta/rtl9602c-linux \
  --rootfs-2021 /ruta/rootfs2021 --rootfs-2022 /ruta/rootfs2022 \
  --rootfs-2026 /ruta/rootfs2026
```

Los informes `reports/calibration-port-tests.json` y
`reports/calibration-backend-tests.json` no incluyen valores de calibración,
identidad ni contraseñas. El primero compara APC, temperatura, FSU y RX con la
implementación nativa de referencia sobre datos sintéticos y el archivo
histórico verificado. El segundo ejecuta ASan/UBSan, inyecta fallos en cada
operación de la secuencia y comprueba la detención incluso cuando una escritura
modificó el bus simulado antes de devolver error. También comprueba el rechazo
de archivos truncados, identidad incorrecta y sondeos que agotan su plazo.

`reports/calibration-version-evidence.json` verifica las 166 secciones fijadas
del contrato V26. Los módulos 2021 y 2022 son idénticos. Comparten con V26 los
loaders A0/A2/A4, setters DAC, temperatura y RX estudiados, pero cambian las
rutinas APC, parámetros de usuario, cold init4, FSU y TXPower2. El port adopta
el contrato V26; no afirma paridad de comportamiento entre las tres versiones.
La tabla A4 con su contador aparece en los tres CLI; esa coincidencia por sí
sola no verifica todos los sitios de llamada de los CLI anteriores.

`reports/calibration-sequence-source.json` registra la procedencia del código
nativo y sus adaptaciones; no se copia un módulo vendor ni parámetros de unidad.
`reports/calibration-mips-size.json` registra 27008 bytes brutos de secciones
de los cuatro objetos MIPS antes del enlace y la compresión. La medida efectiva
de ambos bancos corresponde al `bank-fit.json` de la imagen final.

## Por qué todavía falta el propietario físico

Los tres `etc/scripts/insert_europa.sh` coinciden exactamente: bus I²C 1,
interrupción GPIO29, TXDIS GPIO13 y TXPWR GPIO0. Identifican los pines usados
por stock; no prueban su polaridad eléctrica ni que cualquier estado leído
en el registro GPIO equivalga a silencio óptico.

El bloqueo concreto está dentro de la secuencia revisada. `hg1_seq_cold_init()`
solicita el reset en `0x399`, carga A0/A2/A4 y escribe `0x27b` bit 4 a uno.
Ese bit deshabilita la entrada TXDIS por su lógica invertida. Más tarde
`hg1_seq_rx_init()` modifica el control mediante `0x3c1` y `0x254` según el
byte 1460, y la habilitación de TXDIS según el byte 1477. Por tanto, mantener
GPIO13 alto antes de llamar a cold no demuestra que ese pin siga inhibiendo
el transmisor durante reset, carga y configuración. Sustituir silenciosamente
esas escrituras tampoco reproduciría el arranque stock.

El nuevo observador `audit_hg1_inhibit.py` envuelve los callbacks del backend
real con un bus de memoria y datos sintéticos. Comprueba que se producen
escrituras que deshabilitan TXDIS después de un callback de inhibición exitoso;
no necesita parámetros de unidad ni ejecuta módulos vendor. El informe
`reports/physical-inhibit-audit.json` conserva sólo conteos, cableado del script
y hashes del propio script público del firmware. Su resultado PASS valida
la auditoría y **mantiene el bloqueo físico**.

```sh
python3 tools/tenda-hg1/audit_hg1_inhibit.py \
  --rootfs-2021 /ruta/rootfs2021 --rootfs-2022 /ruta/rootfs2022 \
  --rootfs-2026 /ruta/rootfs2026
```

Para conectar este backend a hardware faltan componentes concretos. El único
dueño de I²C debe ser el transporte SWCORE de Luna, serializado con sus lectores,
diagnósticos y trabajadores; el kernel actual no habilita `CONFIG_I2C`.
Ese dueño debe verificar el identificador completo `82:90`, variante `01`,
retener una barrera física independiente durante toda la secuencia y acotar
cada transacción y la sesión completa. La evidencia actual no califica esa
barrera ni permite deducirla de TXPWR=0. Cerrar un descriptor o matar un proceso
tampoco basta sin una ruta de inhibición que siga viva fuera de userspace.

La supervisión posterior también tiene un contrato identificado en
`rtl9602c-linux/docs/rtl8290b.md`, sección «Stock lifecycle and worker ownership
audit»: FSU usa la cadencia derivada de byte 1508 con HZ=100; DDMI actualiza
inmediatamente y luego cada 300 ticks; el trabajador de ancho de banda espera
500 ticks y depende de su política de habilitación. Este port sólo ejecuta
FSU y el primer ciclo DDMI dentro del replay; no publica esos trabajadores.
Tampoco instala la IRQ GPIO29, sus máscaras/lecturas `0x259`, `0x25a`, `0x381`,
`0x384`, `0x385`, ni la notificación PLOAM event-20. El modo SDK de la IRQ
corresponde a flanco descendente en la evidencia, pero el pin no puede
convertirse directamente en un número de IRQ del nuevo kernel. Antes de
admitir activación deben existir esos dueños, un plazo para FSU pendiente,
cierre ante el primer fallo y una decisión explícita coordinada con GPON.
Llegar a O5 o recibir identidad de fábrica no concede esa autorización.

No se incorpora un puente físico parcial a esta entrega: el replay sigue
siendo exclusivamente de memoria, el arranque sólo valida el plan y prepara
identidad digital bajo guardas, y la ruta del HG1 mantiene hold/laser-off/skip-bosa.
