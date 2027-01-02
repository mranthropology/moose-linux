#!/bin/bash
# Builds the test program for this computer: out/doom/doom-host
set -e
cd "$(dirname "$0")/../.."
S=out/doom/src
SRC=$(ls $S/source/*.c | grep -vE '/(m_recip|w_wad|doom_iwad|i_main|i_audio|i_audio_win|s_mix|s_mix_ref)\.c$')
${CC:-cc} -std=gnu2x -O1 -g ${SAN:-} -w -I$S/include -o out/doom/doom-host $SRC userland/doom/moose.c
