# NX-SpeedTest

Herramienta nativa (`.nro`) para medir el **ancho de banda real** de una Nintendo Switch en **Horizon OS 22.1.0 + Atmosphère 1.11.1**, diseñada específicamente con integración IPC directa para **PHDevHQ/NX-Realtek** (`nxrtlk`).

## Qué lo hace fiel frente a otros speedtests

1. **Compatible con la ABI de FW 22.1.0 / Atmosphère 1.11.1**: se compila con `devkitpro/devkita64:latest` (`libnx >= 4.10.0`), evitando la corrupción de memoria/TLS de binarios antiguos.
2. **Buffers `bsd:u` optimizados**: inicializa `SocketInitConfig` con `tcp_rx_buf_max_size = 512 KB`, `tcp_tx_buf_max_size = 512 KB`, `sb_efficiency = 8` y `num_bsd_sessions = 4` (más `SO_RCVBUF`/`SO_SNDBUF` de `256 KB` por socket).
3. **HTTP plano sin TLS**: evita que el CPU Cortex-A57 limite la medición descifrando HTTPS.
4. **Multi-stream TCP (1, 2 o 4 conexiones en paralelo)**: evita que una sola ventana TCP subestime el ancho de banda real.
5. **Descarte de slow-start (warm-up)** + reloj monotónico por hardware (`armGetSystemTick()` / `armTicksToNs()`).
6. **Telemetría real L2 de `NX-Realtek`**: consulta el servicio IPC `nxrtlk` (comando `0`, struct `0xA0`) antes y después de cada ventana estable para mostrar lado a lado:
   - **Goodput de aplicación** (`Mbps` y `MB/s` reales).
   - **Throughput crudo L2 en `NX-Realtek`** (`Mbps`, `pps`, `overhead %`, y `drops` reales).
   - **Diagnóstico de `memory_mode`** (`MAP` óptimo vs. `DEBUG` fallback lento).
7. **Servidor LAN opcional (`tools/lan_speed_server.py`)**: permite aislar el techo de tu adaptador `RTL8152B` + `NX-Realtek` + USB sin depender del ISP.

## Compilar en GitHub Actions (sin git local)

1. Crea un repositorio en GitHub (ej. `PHDevHQ/NX-SpeedTest`).
2. Sube el contenido de esta carpeta respetando la estructura (`.github/workflows/build.yml`, `Makefile`, `include/`, `source/`, `tools/`).
3. En la pestaña **Actions**, descarga el artifact **`NX-SpeedTest-nro`** (`NX-SpeedTest.nro`).
4. Cópialo a `sdmc:/switch/nx-speedtest/NX-SpeedTest.nro`.

## Controles

- **`A`**: Iniciar test (Ping/RTT + Download + Upload)
- **`X`**: Cambiar streams TCP (`1` / `2` / `4`)
- **`Y`**: Cambiar perfil (`Cloudflare HTTP` / `Servidor LAN` / `Solo Ping`)
- **`L`**: Cambiar duración (`Rápido 6s` / `Fiel 12s` / `Estrés 20s`)
- **`R`**: Refrescar estado `NIFM` y `nxrtlk`
- **`+`**: Salir

## Archivos de configuración y logs en la SD

- `sdmc:/switch/nx-speedtest/config.ini` (se genera solo en el primer arranque)
- `sdmc:/switch/nx-speedtest/results.csv` (histórico para comparar ajustes de `NX-Realtek`)
- `sdmc:/switch/nx-speedtest/latest.txt` (última lectura)

> **Consejo:** Ábrelo en **Title Override** (manteniendo `R` sobre un juego), no en modo Applet desde Álbum.
