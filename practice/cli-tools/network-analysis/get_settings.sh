#!/usr/bin/env bash

ip -br addr > baseline-ip-addresses.txt

ip route > baseline-routes.txt

ss -s > baseline-socket-summary.txt
