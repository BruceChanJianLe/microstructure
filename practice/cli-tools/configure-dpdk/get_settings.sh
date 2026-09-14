#!/usr/bin/env bash

ip -br link > backup-network-before.txt

lspci -nnk | grep -A3 -i -E 'ethernet|network' > backup-pci-before.txt
