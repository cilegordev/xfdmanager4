#!/bin/sh
# Generate the build system, then run configure with your options.
set -e
cd "$(dirname "$0")"
autoreconf -fi
[ -n "$NOCONFIGURE" ] || ./configure "$@"
