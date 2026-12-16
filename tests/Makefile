CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -g \
    -I../components/airdrop/include \
    -I../components/bluetooth/include \
    -I../components/storage/include \
    -I../components/wifi/include \
    -I../components/ui/include \
    -I../components/webui/include \
    -I../drivers/rtl8822cu/port \
    -I../drivers/rtl8822cu/bt \
    -I../apps/airdropd/src

SRC := test_airdrop.c sim_radio.c sim_hci.c \
    ../components/airdrop/src/airdrop.c \
    ../components/airdrop/src/airdrop_ble.c \
    ../components/airdrop/src/awdl.c \
    ../components/airdrop/src/awdl_frame.c \
    ../components/airdrop/src/awdl_ba.c \
    ../components/airdrop/src/awdl_rx_reorder.c \
    ../components/airdrop/src/airdrop_archive.c \
    ../components/airdrop/src/opendrop.c \
    ../components/airdrop/src/opendrop_client.c \
    ../components/airdrop/src/opendrop_tls.c \
    ../components/airdrop/src/opendrop_server.c \
    ../components/airdrop/src/airdrop_mdns.c \
    ../components/airdrop/src/airdrop_crypto.c \
    ../components/bluetooth/src/bt_hci.c \
    ../components/bluetooth/src/bt_ble.c \
    ../drivers/rtl8822cu/bt/rtl8822cu_bt.c \
    ../drivers/rtl8822cu/port/rtl8822cu_awdl.c \
    ../drivers/rtl8822cu/port/rtl8822cu_vendor_awdl.c \
    ../components/storage/src/storage.c \
    ../components/wifi/src/wifi_mgmt.c \
    ../components/ui/src/ui.c \
    ../components/webui/src/webui.c \
    ../components/webui/src/webui_server.c

HDRS := $(wildcard ../components/*/include/*.h) ../apps/airdropd/src/platform.h

.PHONY: all clean
all: test_airdrop

test_airdrop: $(SRC) $(HDRS)
	$(CC) $(CFLAGS) -o $@ $(SRC) -lz

clean:
	rm -f test_airdrop
