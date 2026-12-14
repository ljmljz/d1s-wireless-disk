#!/usr/bin/env python3
"""Apply the AWDL/throughput tuning patch to the fetched libc0607 vendor tree.

The vendor trees are gitignored (see scripts/fetch-driver.sh).  This script is
idempotent and edits drivers/rtl8822cu/vendor/libc0607 in place:

  1. Deeper USB TX buffer ring (NR_XMITBUFF 4 -> 16) and larger aggregate
     buffer (MAX_XMITBUF_SZ 20 KiB -> 32 KiB), inspired by nekodrop's RTL8822CE
     88xx ring-plane pipelining (TX_SLOTS=16).
  2. Monitor raw A-MPDU injection helper
     rtl8822cu_monitor_xmit_mpdus(): packs one TXDESC + MPDU per subframe into
     a single USB bulk-out buffer and lets the 8822C HW aggregate it (AGG_EN /
     DMA_TXAGG_NUM), instead of sending one synchronous mgmt frame at a time.
  3. Sets the injected-frame TXDESC aggregation bits when agg_num > 1.

Compile the vendor tree with -DCONFIG_USB_TX_AGGREGATION (already the default
for non-minimal builds) and call the new helper from the Melis glue
(drivers/rtl8822cu/port/rtl8822cu_vendor_libc0607.c).
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
VENDOR = ROOT / "drivers/rtl8822cu/vendor/libc0607"
MARKER = "RTL8822CU_AWDL_PATCH_V1"

def fail(msg):
    print(f"patch-rtl8822cu-vendor: {msg}", file=sys.stderr)
    raise SystemExit(1)

def patch_file(rel, replacements):
    p = VENDOR / rel
    if not p.exists():
        fail(f"missing {p} (run scripts/fetch-driver.sh first)")
    s = p.read_text(encoding="utf-8")
    if MARKER in s:
        print(f"already patched: {rel}")
        return
    for name, old, new in replacements:
        if s.count(old) != 1:
            fail(f"{rel}: expected one match for {name}, found {s.count(old)}")
        s = s.replace(old, new, 1)
    p.write_text(s, encoding="utf-8")
    print(f"patched: {rel}")

# 1) TX depth tuning + helper macros.
patch_file("include/rtw_xmit.h", [
    ("USB MAX_XMITBUF_SZ",
     "\t\t#else\n\t\t\t#define MAX_XMITBUF_SZ\t(20480)\t/* 20k */\n\t\t#endif\n\t#else\n\t\t#define MAX_XMITBUF_SZ\t(2048)\n\t#endif\n\n\t#ifdef CONFIG_SINGLE_XMIT_BUF\n\t\t#define NR_XMITBUFF\t(1)\n\t#else\n\t\t#define NR_XMITBUFF\t(4)\n\t#endif /* CONFIG_SINGLE_XMIT_BUF */",
     "\t\t#else\n\t\t\t/* RTL8822CU_AWDL_PATCH_V1: 32 KiB aggregate buffer */\n\t\t\t#define MAX_XMITBUF_SZ\t(32768)\n\t\t#endif\n\t#else\n\t\t#define MAX_XMITBUF_SZ\t(2048)\n\t#endif\n\n\t#ifdef CONFIG_SINGLE_XMIT_BUF\n\t\t#define NR_XMITBUFF\t(1)\n\t#else\n\t\t/* RTL8822CU_AWDL_PATCH_V1: deeper USB TX ring (was 4) */\n\t\t#define NR_XMITBUFF\t(16)\n\t#endif /* CONFIG_SINGLE_XMIT_BUF */"),
])

# 2) TXDESC aggregation bits for raw injected frames + raw A-MPDU helper.
patch_file("hal/rtl8822c/usb/rtl8822cu_xmit.c", [
    ("inject txdesc aggregation",
     "\t\tSET_TX_DESC_DATA_STBC_8822C(ptxdesc, pattrib->stbc & 3);\n\t\tSET_TX_DESC_DATA_BW_8822C(ptxdesc, pattrib->bwmode); // 0 - 20 MHz, 1 - 40 MHz, 2 - 80 MHz\n\n\t} else if ((pxmitframe->frame_tag & 0x0f) == DATA_FRAMETAG) {",
     "\t\tSET_TX_DESC_DATA_STBC_8822C(ptxdesc, pattrib->stbc & 3);\n\t\tSET_TX_DESC_DATA_BW_8822C(ptxdesc, pattrib->bwmode); // 0 - 20 MHz, 1 - 40 MHz, 2 - 80 MHz\n\n#if defined(CONFIG_USB_TX_AGGREGATION)\n\t\t/* RTL8822CU_AWDL_PATCH_V1: aggregate injected MPDUs */\n\t\tif (pxmitframe->agg_num > 1) {\n\t\t\tSET_TX_DESC_AGG_EN_8822C(ptxdesc, 1);\n\t\t\tSET_TX_DESC_MAX_AGG_NUM_8822C(ptxdesc, 0x1F);\n\t\t\tSET_TX_DESC_AMPDU_DENSITY_8822C(ptxdesc, 0);\n\t\t\tSET_TX_DESC_DMA_TXAGG_NUM_8822C(ptxdesc, pxmitframe->agg_num);\n\t\t}\n#endif\n\n\t} else if ((pxmitframe->frame_tag & 0x0f) == DATA_FRAMETAG) {"),
    ("monitor ampdu helper",
     "s32 rtl8822cu_mgnt_xmit(PADAPTER padapter, struct xmit_frame *pmgntframe)\n{\n\treturn rtw_dump_xframe(padapter, pmgntframe);\n}\n",
     "s32 rtl8822cu_mgnt_xmit(PADAPTER padapter, struct xmit_frame *pmgntframe)\n{\n\treturn rtw_dump_xframe(padapter, pmgntframe);\n}\n\n/*\n * RTL8822CU_AWDL_PATCH_V1\n *\n * Send a small array of raw 802.11 MPDUs as one USB TX aggregate.  Each MPDU\n * gets its own TXDESC; the first TXDESC carries AGG_EN / DMA_TXAGG_NUM so the\n * 8822C firmware builds the A-MPDU delimiters with Block Ack sequence/rate\n * control.  The MPDUs are the unpacked contents of an AWDL A-MPDU (delimiters\n * are stripped by the caller).\n */\ns32 rtl8822cu_monitor_xmit_mpdus(PADAPTER padapter, const u8 *const *mpdus,\n\t\t\t\t const u16 *lens, u8 count, u8 rate, u8 bw,\n\t\t\t\t u8 sgi, u8 ldpc, u8 stbc, u8 retry)\n{\n#ifdef CONFIG_USB_TX_AGGREGATION\n\tstruct xmit_priv *pxmitpriv;\n\tstruct xmit_buf *pxmitbuf;\n\tstruct xmit_frame frame;\n\tu32 pbuf = 0, pbuf_tail = 0;\n\tu8 ff_hwaddr;\n\tu8 i;\n#ifdef RTW_HALMAC\n\tstruct dvobj_priv *pdvobj;\n#endif\n\n\tif (!padapter || !mpdus || !lens || count == 0 || count > 32)\n\t\treturn _FAIL;\n\tpxmitpriv = &padapter->xmitpriv;\n\tpxmitbuf = rtw_alloc_xmitbuf(pxmitpriv);\n\tif (!pxmitbuf)\n\t\treturn _FAIL;\n\n\tfor (i = 0; i < count; i++) {\n\t\tu8 pkt_offset = (i == 0) ? (PACKET_OFFSET_SZ / 8) : 0;\n\t\tu32 hdr_off = TXDESC_SIZE + pkt_offset * PACKET_OFFSET_SZ;\n\t\tu32 len;\n\n\t\tif (!mpdus[i] || lens[i] == 0)\n\t\t\tgoto fail;\n\t\tlen = (u32)lens[i] + hdr_off;\n\t\tif (_RND8(pbuf + len) > MAX_XMITBUF_SZ)\n\t\t\tgoto fail;\n\n\t\t_rtw_memset(&frame, 0, sizeof(frame));\n\t\tframe.padapter = padapter;\n\t\tframe.frame_tag = MGNT_FRAMETAG;\n\t\tframe.buf_addr = pxmitbuf->pbuf + pbuf;\n\t\tframe.pkt_offset = (s8)pkt_offset;\n\t\tframe.agg_num = (i == 0) ? count : 0;\n\t\tupdate_monitor_frame_attrib(padapter, &frame.attrib);\n\t\tframe.attrib.inject = 0xa5;\n\t\tframe.attrib.pktlen = lens[i];\n\t\tframe.attrib.last_txcmdsz = lens[i];\n\t\tframe.attrib.qsel = QSLT_BE;\n\t\tframe.attrib.priority = 0;\n\t\tif (rate)\n\t\t\tframe.attrib.rate = rate;\n\t\tframe.attrib.bwmode = bw;\n\t\tframe.attrib.sgi = sgi ? _TRUE : _FALSE;\n\t\tframe.attrib.ldpc = ldpc ? _TRUE : _FALSE;\n\t\tframe.attrib.stbc = stbc & 3;\n\t\tframe.attrib.retry_ctrl = retry ? _TRUE : _FALSE;\n\t\tframe.attrib.seqnum = GetSequence(mpdus[i]);\n\t\t_rtw_memcpy(frame.buf_addr + hdr_off, mpdus[i], lens[i]);\n\t\tupdate_txdesc(&frame, frame.buf_addr, lens[i], (u8)(i != 0));\n\t\tpbuf_tail = pbuf + len;\n\t\tpbuf = _RND8(pbuf_tail);\n\t}\n\n\tframe.padapter = padapter;\n\tframe.frame_tag = MGNT_FRAMETAG;\n\tframe.buf_addr = pxmitbuf->pbuf;\n\tframe.pkt_offset = (s8)(PACKET_OFFSET_SZ / 8);\n\tframe.agg_num = count;\n\tupdate_monitor_frame_attrib(padapter, &frame.attrib);\n\tframe.attrib.inject = 0xa5;\n\tframe.attrib.qsel = QSLT_BE;\n\tframe.attrib.priority = 0;\n\tpxmitbuf->priv_data = &frame;\n#ifdef RTW_HALMAC\n\tpdvobj = adapter_to_dvobj(padapter);\n\tpxmitbuf->bulkout_id = rtw_halmac_usb_get_bulkout_id(pdvobj,\n\t\t\t\t\t\t\t    pxmitbuf->pbuf, lens[0]);\n#endif\n\tff_hwaddr = rtw_get_ff_hwaddr(&frame);\n\tif (rtw_write_port(padapter, ff_hwaddr, pbuf_tail,\n\t\t\t   (u8 *)pxmitbuf) != _SUCCESS)\n\t\treturn _FAIL;\n\treturn _SUCCESS;\n\nfail:\n\trtw_free_xmitbuf(pxmitpriv, pxmitbuf);\n\treturn _FAIL;\n#else\n\t(void)padapter;\n\t(void)mpdus;\n\t(void)lens;\n\t(void)count;\n\t(void)rate;\n\t(void)bw;\n\t(void)sgi;\n\t(void)ldpc;\n\t(void)stbc;\n\t(void)retry;\n\treturn _FAIL;\n#endif\n}\n"),
])

patch_file("hal/rtl8822c/usb/rtl8822cu.h", [
    ("prototype",
     "s32 rtl8822cu_mgnt_xmit(PADAPTER, struct xmit_frame *);\n",
     "s32 rtl8822cu_mgnt_xmit(PADAPTER, struct xmit_frame *);\n/* RTL8822CU_AWDL_PATCH_V1: raw A-MPDU injection */\ns32 rtl8822cu_monitor_xmit_mpdus(PADAPTER, const u8 *const *, const u16 *,\n\t\t\t\t u8, u8, u8, u8, u8, u8, u8);\n"),
])
