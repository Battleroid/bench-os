#!/bin/sh
# Build and run the Meshtastic codec test on the PC: sim/tests/run_mesh_decode.sh [capture.txt]
set -e
D=$(cd "$(dirname "$0")/../.." && pwd)
cc -O1 -Wall -Wextra -Wno-missing-field-initializers -I"$D/sim" -I"$D/firmware/managed_components/lvgl__lvgl" -DLV_CONF_INCLUDE_SIMPLE -I"$D/firmware/components/t5desk/include" \
   -DMESH_TEST "$D/sim/tests/mesh_decode.c" "$D/firmware/components/t5desk/mesh/mesh.c" "$D/firmware/components/t5desk/mesh/pb.c" -o /tmp/mesh_decode
/tmp/mesh_decode "$@"
