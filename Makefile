BLOCKSDS	?= /opt/blocksds/core
BLOCKSDSEXT	?= /opt/blocksds/external

NAME		:= lagoon
GAME_TITLE	:= Microsoft Surface Lagoon
GAME_SUBTITLE	:= Fish pond for DS
GAME_AUTHOR	:= Homebrew
GAME_ICON	:= icon.bmp

include $(BLOCKSDS)/sys/default_makefiles/rom_arm9/Makefile
