#!/bin/sh
# Generate the build system with xfce4-dev-tools, then run configure.
set -e
cd "$(dirname "$0")"
command -v xdt-autogen >/dev/null || { echo "install xfce4-dev-tools first"; exit 1; }
exec xdt-autogen "$@"
