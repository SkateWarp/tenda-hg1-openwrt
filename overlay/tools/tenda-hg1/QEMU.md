# Intento de ejecutar la imagen HG1 en QEMU

Se intenta el kernel ELF **sin modificar** de esta compilación, con QEMU
MIPS big endian, CPU `4Kc` y 32 MiB. También se ejecuta el BusyBox extraído
del SquashFS real, con su cargador y libc. No se ejecuta `/sbin/init` en el
host, no se conectan redes ni se accede a una ONT.

```sh
python3 tools/tenda-hg1/qemu_firmware.py
```

Los resultados, comandos, hashes y trazas quedan en `artifacts/hg1/qemu/`.
El comando devuelve un informe del intento: **no es una prueba de arranque
superada**. Cada proceso tiene límites de tiempo y tamaño de traza y se
deshabilitan los volcados de memoria.

## Resultado de esta revisión

- **Malta/4Kc:** el cargador rechaza el solapamiento de su PROM en la dirección
  física `0x2000` con el segmento ELF del HG1. No llega a ejecutar Linux.
  Se solicita adjuntar el SquashFS real como medio de solo lectura; no se
  sustituye la raíz por una distribución preparada para Malta.
- **MIPSsim/4Kc:** ejecuta `kernel_entry`, `start_kernel` y `prom_init` del
  kernel del HG1. En `prom_init`, escribir en `0xb8001300` —dirección física
  `0x18001300`, registro de interrupciones del RTL9602C— provoca una excepción
  de bus. Ese periférico no existe en esta máquina emulada. No llega a init.
- **BusyBox del HG1 en qemu-mips:** el cargador empieza a ejecutarse, pero
  termina con `SIGILL` en `0x40634000`, la instrucción Lexra `mflxc0 $3,$8`
  utilizada por esta musl para obtener el puntero de hilo. No llega a `echo`.

El ejecutable instalado es QEMU 4.2.1. Su lista de CPU no contiene RLX5281,
Lexra ni Taroko y no hay máquina RTL9602C. `4Kc` comparte parte del repertorio
MIPS de 32 bits y el orden big endian, pero tiene otro CP0, MMU y modelo de
excepciones. El HG1 necesita además NOR/SPI, IRQ, temporizadores, GPIO/I2C,
Ethernet/DMA, GPON y RTL8290B. Escoger solo una CPU MIPS no emula esos bloques.
La documentación y las definiciones actuales de QEMU consultadas tampoco
ofrecen un modelo exacto del HG1:

- [Emulación MIPS oficial](https://www.qemu.org/docs/master/system/target-mips.html).
- [Definiciones de CPU MIPS](https://github.com/qemu/qemu/blob/master/target/mips/cpu-defs.c.inc).

Las pruebas de óptica, NOR y datapath que sí pasan en QEMU son ejecutables
independientes con llamadas al sistema mínimas y límites de hardware
simulados. No usan la musl/TLS del firmware y no sustituyen el intento de
arranque completo descrito aquí. No se cambia el firmware para ocultar
estas incompatibilidades del emulador.
