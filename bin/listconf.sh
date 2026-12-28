#!/bin/bash

set -e
: "${CORNELIA_HOME:?CORNELIA_HOME must be set}"
binary="$CORNELIA_HOME/bin/cornelia_d"
[[ -x "$binary" ]] || binary="$CORNELIA_HOME/bin/cornelia_tls"
LD_LIBRARY_PATH="$CORNELIA_HOME/openssl:$CORNELIA_HOME/libz${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$binary" -i
