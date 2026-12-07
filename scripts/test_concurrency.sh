#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
PORT="${1:-15432}"

SERVER_BIN="${BUILD_DIR}/db_server"
CLIENT_BIN="${BUILD_DIR}/db_client"
SEED_BIN="${BUILD_DIR}/seed_data"

if [[ ! -x "${SERVER_BIN}" || ! -x "${CLIENT_BIN}" || ! -x "${SEED_BIN}" ]]; then
    echo "[test_concurrency] Compilando seed_data, db_server y db_client..."
    make -C "${ROOT_DIR}" seed_data db_server db_client
fi

if [[ ! -f "${ROOT_DIR}/data/empleados.tbl" || ! -f "${ROOT_DIR}/data/departamentos.tbl" || ! -f "${ROOT_DIR}/data/proyectos.tbl" ]]; then
    echo "[test_concurrency] Poblando tablas en disco con seed_data..."
    "${SEED_BIN}" --rows 1200 --data-dir "${ROOT_DIR}/data"
fi

TMP_DIR="$(mktemp -d)"
SERVER_PID=""

cleanup() {
    if [[ -n "${SERVER_PID}" ]] && kill -0 "${SERVER_PID}" 2>/dev/null; then
        kill -INT "${SERVER_PID}" 2>/dev/null || true
        wait "${SERVER_PID}" 2>/dev/null || true
    fi
    rm -rf "${TMP_DIR}"
}
trap cleanup EXIT

echo "[test_concurrency] Iniciando db_server en puerto ${PORT}..."
"${SERVER_BIN}" --port "${PORT}" --schema "${ROOT_DIR}/data/schema.csv" >"${TMP_DIR}/server.log" 2>&1 &
SERVER_PID=$!

# Esperar a que el servidor abra el puerto
sleep 0.5
if ! kill -0 "${SERVER_PID}" 2>/dev/null; then
    echo "[ERROR] db_server fallo al iniciar:"
    cat "${TMP_DIR}/server.log"
    exit 1
fi

run_client_batch() {
    local id="$1"
    local out="${TMP_DIR}/client_${id}.out"
    {
        for i in $(seq 1 10); do
            echo "SELECT * FROM empleados;"
            echo "SELECT * FROM departamentos;"
            echo "SELECT * FROM empleados WHERE id = 999999;"
            echo "SELECT * FROM no_existe;"
        done
        echo "exit"
    } | "${CLIENT_BIN}" 127.0.0.1 "${PORT}" >"${out}" 2>&1
}

echo "[test_concurrency] Lanzando 5 clientes simultaneos + 1 desconexion abrupta..."
PIDS=()
for c in 1 2 3 4 5; do
    run_client_batch "${c}" &
    PIDS+=($!)
done

# Cliente 6 envia consulta continua y es terminado abruptamente (simula Ctrl+C / SIGKILL)
(
    while true; do
        echo "SELECT * FROM proyectos;"
        sleep 0.05
    done
) | "${CLIENT_BIN}" 127.0.0.1 "${PORT}" >"${TMP_DIR}/client_abrupt.out" 2>&1 &
ABRUPT_PID=$!
sleep 0.2
kill -9 "${ABRUPT_PID}" 2>/dev/null || true
wait "${ABRUPT_PID}" 2>/dev/null || true

FAIL=0
for idx in "${!PIDS[@]}"; do
    c=$((idx + 1))
    if ! wait "${PIDS[$idx]}"; then
        echo "[FALLO] Cliente ${c} termino con error."
        FAIL=1
    fi
done

if ! kill -0 "${SERVER_PID}" 2>/dev/null; then
    echo "[FALLO] db_server murio tras desconexion abrupta o concurrencia."
    cat "${TMP_DIR}/server.log"
    exit 1
fi

# Verificar que los 5 clientes recibieron sus respuestas completas sin mezcla de tramas
for c in 1 2 3 4 5; do
    out="${TMP_DIR}/client_${c}.out"
    ok_rows=$(grep -cE "\([1-9][0-9]{3,} filas\)" "${out}" || true)
    zero_rows=$(grep -c "(0 filas)" "${out}" || true)
    sem_errs=$(grep -c "\[ERROR - SEMANTIC\]" "${out}" || true)
    if [[ "${ok_rows}" -lt 20 || "${zero_rows}" -lt 10 || "${sem_errs}" -lt 10 ]]; then
        echo "[FALLO] Cliente ${c} tuvo conteo inesperado (ok_rows=${ok_rows}, zero=${zero_rows}, sem=${sem_errs})"
        cat "${out}"
        FAIL=1
    else
        echo "  [OK] Cliente ${c}: 20 tablas (>=1000 filas), 10 de 0 filas y 10 errores semanticos intactos."
    fi
done

if [[ "${FAIL}" -ne 0 ]]; then
    exit 1
fi

echo "[test_concurrency] EXITO: 5 clientes simultaneos y desconexion abrupta superados sin corrupcion."
