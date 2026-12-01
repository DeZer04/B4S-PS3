#!/bin/bash
# The locked A/B run rn_ab1 (segments embedded: wsl.exe re-joins arguments and loses the quoting).
# A/A + 3 pairs pool/slots (exact floats), 3 pairs exact/approximate audio floats (slots on),
# 3 pairs pool/slots on 2 vCPUs. 25-s segments.
bash /mnt/c/Users/user/eng_tools/research/rn_eng_measure.sh rn_ab1 25 "0:all:0 0:all:0 6:all:0 0:all:0 6:all:0 0:all:0 6:all:0 0:all:0 6:all:1 6:all:0 6:all:1 6:all:0 6:all:1 6:all:0 0:0,2:0 6:0,2:0 0:0,2:0 6:0,2:0 0:0,2:0 6:0,2:0"
