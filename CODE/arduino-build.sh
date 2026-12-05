#!/usr/bin/env bash
set -euo pipefail

code="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
case "${1:-}" in
  uno)
    arduino-cli compile --fqbn arduino:avr:uno "$code/uno"
    ;;
  stm32)
    staging="$(mktemp -d)"
    trap 'rm -rf "$staging"' EXIT
    mkdir "$staging/stm32"
    sed 's|"../common/radio.h"|"radio.h"|' "$code/stm32/stm32.ino" > "$staging/stm32/stm32.ino"
    cp "$code/common/"*.h "$staging/stm32/"
    arduino-cli compile --fqbn 'STMicroelectronics:stm32:Nucleo_64:pnum=NUCLEO_F103RB' \
      --output-dir "${2:-$PWD/stm32-build}" "$staging/stm32"
    ;;
  *)
    echo "Usage: $0 uno | stm32 [output-directory]" >&2
    exit 2
    ;;
esac
