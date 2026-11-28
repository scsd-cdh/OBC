#!/bin/sh
exec docker run --rm --platform linux/amd64 \
  -e DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 \
  -v "$HOME/projects:$HOME/projects" \
  -w "$PWD" \
  ubuntu:22.04 \
  "$HOME/projects/obc-zephyr/build-cdh-retry/_asn1scc_tool/asn1scc" "$@"