#!/bin/sh
# Start de simulator: http://localhost:8000/viewer/?scene=../scenes/sample
cd "$(dirname "$0")"
echo "Open http://localhost:8000/viewer/?scene=../scenes/${1:-sample}"
exec python3 -m http.server 8000
