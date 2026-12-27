#include "rtl8822cu_devourer.h"
#include "rtl8822cu_os.h"
#include "awdl_ba.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <unistd.h>
#include <ktimer.h>
#include <cstring>
#include "melis_rx_ring.h"
#include <new>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ChannelFreq.h"
#include "IRadio.h"
#include "IRtlRadio.h"
#include "RadiotapBuilder.h"
#include "RxPacket.h"
#include "SelectedChannel.h"
#include "AmpduMode.h"
#include "TxMode.h"
#include "TxReport.h"
#include "RtlAdapter.h"
#include "Transport.h"
#include "jaguar3/RtlJaguar3Device.h"
#include "jaguar3/ChipVariant.h"
#include "rtl8822cu_usb_melis.h"
#include "logger.h"

namespace {

constexpr uint16_t kDefaultVid = 0x0bda;
constexpr uint16_t kDefaultPid = 0xc82c;
constexpr size_t kRxMaxFrame = 12800;
/* Fixed-slot ring: 128 x 16 KiB = 2 MiB, same memory budget as the old byte
 * ring, but pop hands a slot pointer to the main loop without copying. */
constexpr size_t kRxQueueDepth = 128;
constexpr size_t kRxQueueSlotBytes = 16384;
static_assert(kRxMaxFrame <= kRxQueueSlotBytes);
constexpr uint32_t kMaxPollFrames = 256;

uint64_t host_monotonic_us();

struct RxSlot {
    uint32_t len;
    int8_t rssi;
    uint32_t tsfl;
    uint16_t rate;
    uint8_t bw;
    bool ampdu;
    uint64_t enq_us;
};

Logger_t make_logger(int level) {
    auto logger = std::make_shared<Logger>();
    switch (level) {
    case 0: logger->set_level(Logger::Level::Trace); break;
    case 1: logger->set_level(Logger::Level::Debug); break;
    case 2: logger->set_level(Logger::Level::Info); break;
    case 3: logger->set_level(Logger::Level::Warn); break;
    case 4: logger->set_level(Logger::Level::Error); break;
    case 5: logger->set_level(Logger::Level::Silent); break;
    default: logger->set_level(Logger::Level::Warn); break;
    }
    return logger;
}

ChannelWidth_t width_from_mhz(uint8_t mhz) {
    switch (mhz) {
    case 40: return CHANNEL_WIDTH_40;
    case 80: return CHANNEL_WIDTH_80;
    case 160: return CHANNEL_WIDTH_160;
    default: return CHANNEL_WIDTH_20;
    }
}

uint8_t mhz_from_width(ChannelWidth_t w) {
    switch (w) {
    case CHANNEL_WIDTH_40: return 40;
    case CHANNEL_WIDTH_80: return 80;
    case CHANNEL_WIDTH_160: return 160;
    default: return 20;
    }
}

void set_err(char *err, size_t cap, const char *msg) {
    if (!err || !cap)
        return;
    std::snprintf(err, cap, "%s", msg ? msg : "unknown error");
}

} // namespace


namespace devourer {
class MelisTransport final : public ITransport {
  Logger_t logger_;
  rtl_melis_usb_info info_{};
  void (*rx_notify_)();
  std::mutex rx_parse_mu;
  std::atomic<uint64_t> ctrl_xfers_{0};
  std::atomic<uint64_t> tx_submitted_{0};
  std::atomic<uint64_t> tx_failed_{0};
  std::atomic<int> tx_last_rc_{0};
  std::atomic<bool> tx_last_timeout_{false};
  std::atomic<uint32_t> tx_fail_logs_{0};
  std::atomic<uint64_t> rx_ok_calls_{0};
  std::atomic<uint64_t> rx_bytes_{0};
  std::atomic<uint64_t> rx_timeouts_{0};
  std::atomic<uint64_t> rx_errs_{0};
  std::atomic<uint32_t> rx_max_len_{0};

  int ctrl(uint8_t rtype, uint8_t req, uint16_t val, uint16_t idx, void *data, uint16_t len) {
    ctrl_xfers_.fetch_add(1, std::memory_order_relaxed);
    return rtl8822cu_usb_wifi_control(rtype, req, val, idx, data, len, 500);
  }
public:
  MelisTransport(Logger_t logger, void (*notify)())
      : logger_(std::move(logger)), rx_notify_(notify) {
    rtl8822cu_usb_melis_get_wifi(&info_);
  }
  bool is_usb() const override { return true; }
  uint8_t read8(uint16_t reg) override { uint8_t v = 0; ctrl(0xc0, 5, reg, 0, &v, 1); return v; }
  uint16_t read16(uint16_t reg) override { uint16_t v = 0; ctrl(0xc0, 5, reg, 0, &v, 2); return v; }
  uint32_t read32(uint16_t reg) override { uint32_t v = 0; ctrl(0xc0, 5, reg, 0, &v, 4); return v; }
  bool write8(uint16_t reg, uint8_t v) override { return ctrl(0x40, 5, reg, 0, &v, 1) == 1; }
  bool write16(uint16_t reg, uint16_t v) override { return ctrl(0x40, 5, reg, 0, &v, 2) == 2; }
  bool write32(uint16_t reg, uint32_t v) override { return ctrl(0x40, 5, reg, 0, &v, 4) == 4; }
  bool write32_wide(uint32_t addr, uint32_t v) override {
    return ctrl(0x40, 5, (uint16_t)(addr & 0xffff), (uint16_t)(addr >> 16), &v, 4) == 4;
  }
  uint32_t read32_wide(uint32_t addr) override {
    uint32_t v = 0;
    if (ctrl(0xc0, 5, (uint16_t)(addr & 0xffff), (uint16_t)(addr >> 16), &v, 4) == 4)
      return v;
    return 0xffffffffu;
  }
  bool write_bytes(uint16_t reg, const uint8_t *p, size_t n) override {
    if (n > 0xffff) return false;
    return ctrl(0x40, 5, reg, 0, const_cast<uint8_t *>(p), (uint16_t)n) == (int)n;
  }
  void write_batch_begin() override {}
  bool write_batch_end() override { return true; }
  void flush_writes() override {}
  uint64_t ctrl_xfers() const override { return ctrl_xfers_.load(std::memory_order_relaxed); }

  bool tx_async_self_reaping() const override { return true; }
  bool tx_async(uint8_t ep, uint8_t *buf, size_t len, unsigned timeout_ms) override {
    /* Submit into the persistent async bulk-OUT ring; completions are reaped
     * on the next call and failures recover the endpoint with cancel +
     * clear_halt. Keeps AWDL ACK TX off the main thread's critical path. */
    unsigned tmo = timeout_ms ? timeout_ms : 200u;
    if (tmo > 250u)
      tmo = 250u;
    tx_submitted_.fetch_add(1, std::memory_order_relaxed);
    int rc = rtl8822cu_usb_wifi_bulk_out_async(ep, buf, (uint32_t)len, tmo);
    if (rc == 0) {
      tx_last_rc_.store(0, std::memory_order_relaxed);
      return true;
    }
    tx_failed_.fetch_add(1, std::memory_order_relaxed);
    tx_last_rc_.store(rc, std::memory_order_relaxed);
    tx_last_timeout_.store(rc == -110 || rc == -116, std::memory_order_relaxed);
    uint32_t nlog = tx_fail_logs_.fetch_add(1, std::memory_order_relaxed);
    if (nlog < 8 || (nlog % 1000u) == 0)
      printf("[wifi] TX ep=0x%02x async submit fail rc=%d len=%u\n",
             ep, rc, (unsigned)len);
    return false;
  }
  int tx_sync(uint8_t ep, uint8_t *buf, size_t len, int timeout_ms) override {
    uint32_t act = 0;
    tx_submitted_.fetch_add(1, std::memory_order_relaxed);
    int rc = rtl8822cu_usb_wifi_bulk_out(ep, buf, (uint32_t)len,
                                         timeout_ms > 0 ? (uint32_t)timeout_ms : 500u, &act);
    if (rc != 0 || act != len) {
      tx_failed_.fetch_add(1, std::memory_order_relaxed);
      tx_last_rc_.store(rc ? rc : devourer::kTxShortWriteRc, std::memory_order_relaxed);
      tx_last_timeout_.store(rc == -110, std::memory_order_relaxed);
      return -1;
    }
    tx_last_rc_.store(0, std::memory_order_relaxed);
    return (int)act;
  }
  void rx_loop(int buf_size, int n_xfers, const std::function<void(const uint8_t *, int)> &on_data,
               const std::function<bool()> &should_stop) override {
    if (buf_size < 512) buf_size = 512;
    struct RxLoopCtx {
      MelisTransport *self;
      const std::function<void(const uint8_t *, int)> *on_data;
      const std::function<bool()> *should_stop;
    };
    RxLoopCtx c{this, &on_data, &should_stop};
    auto data_cb = +[](const uint8_t *data, uint32_t len, void *p) {
      RxLoopCtx *cc = static_cast<RxLoopCtx *>(p);
      MelisTransport *self = cc->self;
      self->rx_ok_calls_.fetch_add(1, std::memory_order_relaxed);
      self->rx_bytes_.fetch_add(len, std::memory_order_relaxed);
      uint32_t prev = self->rx_max_len_.load(std::memory_order_relaxed);
      while (len > prev &&
             !self->rx_max_len_.compare_exchange_weak(
                 prev, len, std::memory_order_relaxed))
        ;
      {
        std::lock_guard<std::mutex> lk(self->rx_parse_mu);
        if (cc->on_data && *cc->on_data)
          (*cc->on_data)(data, (int)len);
      }
      if (self->rx_notify_)
        self->rx_notify_();
    };
    auto stop_cb = +[](void *p) -> int {
      RxLoopCtx *cc = static_cast<RxLoopCtx *>(p);
      return (cc->should_stop && *cc->should_stop && (*cc->should_stop)()) ? 1 : 0;
    };
    int rc = rtl8822cu_usb_wifi_rx_loop((uint32_t)buf_size, n_xfers, data_cb,
                                        &c, stop_cb, &c);
    if (rc != 0) {
      rx_errs_.fetch_add(1, std::memory_order_relaxed);
      printf("[wifi] RX ring loop exit rc=%d\n", rc);
    }
  }
  int rx_raw(uint8_t *buf, int len, int timeout_ms) override {
    uint32_t act = 0;
    int rc = rtl8822cu_usb_wifi_bulk_in(info_.ep_in, buf, (uint32_t)len,
                                        timeout_ms > 0 ? (uint32_t)timeout_ms : 500u, &act);
    return rc == 0 ? (int)act : -1;
  }
  void clear_halt(uint8_t ep) override { (void)rtl8822cu_usb_wifi_clear_halt(ep); }
  UsbLinkInfo usb_info() const override {
    UsbLinkInfo i;
    i.valid = true;
    i.vid = info_.vid;
    i.pid = info_.pid;
    i.speed = (int)info_.speed;
    i.bulk_in_ep = info_.ep_in;
    for (int n = 0; n < info_.n_bulk_out; n++) i.bulk_out_eps.push_back(info_.bulk_out[n]);
    return i;
  }
  void rx_usb_stats(uint64_t *ok, uint64_t *bytes, uint32_t *max_len,
                    uint64_t *timeouts, uint64_t *errs) const {
    if (ok) *ok = rx_ok_calls_.load(std::memory_order_relaxed);
    if (bytes) *bytes = rx_bytes_.load(std::memory_order_relaxed);
    if (max_len) *max_len = rx_max_len_.load(std::memory_order_relaxed);
    if (timeouts) *timeouts = rx_timeouts_.load(std::memory_order_relaxed);
    if (errs) *errs = rx_errs_.load(std::memory_order_relaxed);
  }
  TxStats tx_stats() const override {
    TxStats st;
    uint32_t inflight = 0;
    uint64_t comp_failed = 0;
    int comp_last_rc = 0;
    rtl8822cu_usb_wifi_tx_ring_stats(&inflight, &comp_failed, &comp_last_rc);
    st.submitted = tx_submitted_.load(std::memory_order_relaxed);
    st.failed = tx_failed_.load(std::memory_order_relaxed) + comp_failed;
    st.inflight = inflight;
    int last_rc = tx_last_rc_.load(std::memory_order_relaxed);
    st.last_error_rc = last_rc ? last_rc : comp_last_rc;
    st.last_was_timeout = tx_last_timeout_.load(std::memory_order_relaxed);
    return st;
  }
};
} // namespace devourer

struct rtl8822cu_dev {
    Logger_t logger;
    IRtlRadio *radio = nullptr;
    std::shared_ptr<devourer::MelisTransport> transport;
    devourer::TxMode tx_mode;
    devourer::TxMode data_tx_mode;
    bool data_tx_mode_enabled = false;
    bool keep_corrupted = false;
    uint8_t data_nss = 1;
    uint8_t data_mcs = 9;
    std::atomic<bool> stop_event{false};
    std::atomic<bool> rx_running{false};
    std::thread event_thread;
    std::thread rx_thread;
    bool threads_started = false;
    bool raw_bound = false;

    std::mutex txr_mu;
    uint64_t txr_reports = 0;
    uint64_t txr_ok = 0;
    uint64_t txr_drop = 0;
    uint64_t txr_ok_kind[3] = {};
    uint64_t txr_drop_kind[3] = {};
    uint8_t txr_tag_kind[256] = {};
    uint64_t txr_retries_sum = 0;
    uint64_t txr_retries_max = 0;
    uint64_t txr_rate_hist[128] = {};
    uint64_t txr_ok_rate_hist[128] = {};
    uint64_t txr_drop_rate_hist[128] = {};
    uint64_t txr_submit_us[256] = {};
    uint64_t txr_lat_count = 0;
    uint64_t txr_lat_sum_us = 0;
    uint64_t txr_lat_max_us = 0;
    uint64_t txr_lat_hist[5] = {};

    std::mutex rx_mu;
    using RxRing = MelisRxRing<RxSlot, kRxQueueDepth, kRxQueueSlotBytes>;
    std::unique_ptr<RxRing> rxq;
    uint32_t rx_dropped = 0;
    uint64_t rx_frames_total = 0;
    uint64_t rx_crc_errs = 0;
    uint64_t rx_icv_errs = 0;
    uint64_t rx_crc_data = 0;
    uint64_t rx_crc_self = 0;
    uint64_t rx_crc_long = 0;
    uint64_t rx_tsf_regress = 0;
    uint32_t rx_last_any_tsfl = 0;
    bool rx_have_any_tsfl = false;
    uint64_t rx_paggr_total = 0;
    uint64_t rx_ppdu_total = 0;
    uint32_t rx_ppdu_run = 0;
    uint32_t rx_ppdu_run_max = 0;
    uint8_t rx_ppdu_last = 0;
    bool rx_ppdu_have = false;
    uint64_t rx_data_ppdu_hist[8] = {};
    uint32_t rx_data_ppdu_run = 0;
    uint64_t rx_signal_count = 0;
    uint64_t rx_rssi_sum = 0;
    uint32_t rx_rssi_min = 0;
    uint32_t rx_rssi_max = 0;
    uint64_t rx_snr_count = 0;
    int64_t rx_snr_sum = 0;
    int32_t rx_snr_min = 0;
    int32_t rx_snr_max = 0;
    uint64_t rx_data_frames = 0;
    uint64_t rx_data_bytes = 0;
    uint64_t rx_gap_hist[8] = {};
    uint64_t rx_gap_total_us = 0;
    uint64_t rx_gap_max_us = 0;
    uint64_t rx_gap_count = 0;
    uint64_t rx_tsf_gap_hist[8] = {};
    uint64_t rx_tsf_gap_total_us = 0;
    uint64_t rx_tsf_gap_max_us = 0;
    uint64_t rx_tsf_gap_count = 0;
    uint32_t rx_last_data_tsfl = 0;
    bool rx_last_data_tsfl_valid = false;
    uint64_t rx_last_data_us = 0;
    uint8_t rx_data_filter[6] = {};
    bool rx_data_filter_set = false;
    uint64_t poll_frames = 0;
    uint64_t poll_delay_sum_us = 0;
    uint64_t poll_delay_max_us = 0;
    uint32_t rxq_max_depth = 0;
    rtl8822cu_rx_cb rx_cb = nullptr;
    void *rx_ctx = nullptr;
    struct rtw_raw_backend raw_backend{};
    bool have_tsf = false;
    uint64_t last_tsf_us = 0;
    uint64_t last_tsf_host_us = 0;
    uint64_t last_tsf_try_us = 0;
    /* RX-descriptor 1 MHz TSF domain (published by the RX thread, seqlock). */
    bool have_rx_tsf = false;
    uint32_t last_rx_tsfl = 0;
    uint64_t last_rx_host_us = 0;
    uint32_t rx_tsf_seq = 0;

    explicit rtl8822cu_dev(Logger_t l) : logger(std::move(l)) {}
};

namespace {

void event_loop(rtl8822cu_dev *dev) { (void)dev; }

void enqueue_rx(rtl8822cu_dev *dev, const Packet &packet) {
    if (packet.RxAtrib.pkt_rpt_type != RX_PACKET_TYPE::NORMAL_RX)
        return;
    bool crc_err = packet.RxAtrib.crc_err;
    bool icv_err = packet.RxAtrib.icv_err;
    if (crc_err || icv_err) {
        if (crc_err) {
            __atomic_add_fetch(&dev->rx_crc_errs, 1, __ATOMIC_RELAXED);
            const uint8_t *raw = packet.Data.data();
            size_t rlen = packet.Data.size();
            if (rlen >= 24 && (raw[0] & 0x0c) == 0x08)
                __atomic_add_fetch(&dev->rx_crc_data, 1, __ATOMIC_RELAXED);
            if (rlen >= 10 && dev->rx_data_filter_set &&
                memcmp(raw + 4, dev->rx_data_filter, 6) == 0)
                __atomic_add_fetch(&dev->rx_crc_self, 1, __ATOMIC_RELAXED);
            if (rlen > 200)
                __atomic_add_fetch(&dev->rx_crc_long, 1, __ATOMIC_RELAXED);
        }
        if (icv_err)
            __atomic_add_fetch(&dev->rx_icv_errs, 1, __ATOMIC_RELAXED);
        if (!dev->keep_corrupted)
            return;
    }
    size_t len = packet.Data.size();
    if (packet.RxAtrib.fcs_present && len > 4)
        len -= 4;
    if (len < 24)
        return;
    if (len > kRxMaxFrame)
        return;

    const uint8_t *data = packet.Data.data();
    bool is_data = (data[0] & 0x0c) == 0x08;
    if (is_data && dev->rx_data_filter_set &&
        memcmp(data + 4, dev->rx_data_filter, 6) != 0)
        is_data = false;

    /* Single producer (RX thread): the ring itself is SPSC lock-free, and the
     * remaining fields below are diagnostic counters. Avoid taking rx_mu per
     * frame; readers tolerate an in-flight counter snapshot. */
    dev->rx_frames_total++;
    if (packet.RxAtrib.paggr)
        dev->rx_paggr_total++;
    const bool new_ppdu =
        !dev->rx_ppdu_have || packet.RxAtrib.ppdu_cnt != dev->rx_ppdu_last;
    if (new_ppdu) {
        dev->rx_ppdu_total++;
        dev->rx_ppdu_run = 1;
        dev->rx_ppdu_last = packet.RxAtrib.ppdu_cnt;
        dev->rx_ppdu_have = true;
        if (dev->rx_data_ppdu_run > 0) {
            unsigned b = dev->rx_data_ppdu_run > 8
                             ? 7 : (dev->rx_data_ppdu_run - 1);
            dev->rx_data_ppdu_hist[b]++;
        }
        dev->rx_data_ppdu_run = is_data ? 1 : 0;
    } else {
        dev->rx_ppdu_run++;
        if (is_data)
            dev->rx_data_ppdu_run++;
    }
    if (dev->rx_ppdu_run > dev->rx_ppdu_run_max)
        dev->rx_ppdu_run_max = dev->rx_ppdu_run;

    RxSlot slot{};
    slot.len = static_cast<uint32_t>(len);
    slot.rssi = static_cast<int8_t>(packet.RxAtrib.rssi[0]);
    slot.tsfl = packet.RxAtrib.tsfl;
    slot.rate = packet.RxAtrib.data_rate;
    slot.bw = packet.RxAtrib.bw;
    slot.ampdu = packet.RxAtrib.paggr;
    slot.enq_us = host_monotonic_us();
    if (dev->rx_have_any_tsfl &&
        (int32_t)(slot.tsfl - dev->rx_last_any_tsfl) < 0)
        dev->rx_tsf_regress++;
    dev->rx_last_any_tsfl = slot.tsfl;
    dev->rx_have_any_tsfl = true;
    if (is_data) {
        if (!crc_err && packet.RxAtrib.physt) {
            uint32_t r = packet.RxAtrib.rssi[0];
            if (r > 0) {
                dev->rx_signal_count++;
                dev->rx_rssi_sum += r;
                if (!dev->rx_rssi_min || r < dev->rx_rssi_min)
                    dev->rx_rssi_min = r;
                if (r > dev->rx_rssi_max)
                    dev->rx_rssi_max = r;
            }
            int32_t s = packet.RxAtrib.snr[0];
            if (s != 0) {
                dev->rx_snr_count++;
                dev->rx_snr_sum += s;
                if (dev->rx_snr_count == 1 || s < dev->rx_snr_min)
                    dev->rx_snr_min = s;
                if (dev->rx_snr_count == 1 || s > dev->rx_snr_max)
                    dev->rx_snr_max = s;
            }
        }
        __atomic_add_fetch(&dev->rx_data_frames, 1, __ATOMIC_RELAXED);
        dev->rx_data_bytes += len;
        if (dev->rx_last_data_us && slot.enq_us >= dev->rx_last_data_us) {
            uint64_t gap = slot.enq_us - dev->rx_last_data_us;
            unsigned b = gap <= 100 ? 0 : gap <= 250 ? 1 : gap <= 500 ? 2 :
                         gap <= 1000 ? 3 : gap <= 2000 ? 4 : gap <= 5000 ? 5 :
                         gap <= 10000 ? 6 : 7;
            dev->rx_gap_hist[b]++;
            dev->rx_gap_total_us += gap;
            if (gap > dev->rx_gap_max_us)
                dev->rx_gap_max_us = gap;
            dev->rx_gap_count++;
        }
        dev->rx_last_data_us = slot.enq_us;
        if (dev->rx_last_data_tsfl_valid) {
            int32_t dts = (int32_t)(slot.tsfl - dev->rx_last_data_tsfl);
            if (dts >= 0 && dts < 1000000) {
                uint64_t gap = (uint64_t)dts;
                unsigned b = gap <= 100 ? 0 : gap <= 250 ? 1 :
                             gap <= 500 ? 2 : gap <= 1000 ? 3 :
                             gap <= 2000 ? 4 : gap <= 5000 ? 5 :
                             gap <= 10000 ? 6 : 7;
                dev->rx_tsf_gap_hist[b]++;
                dev->rx_tsf_gap_total_us += gap;
                if (gap > dev->rx_tsf_gap_max_us)
                    dev->rx_tsf_gap_max_us = gap;
                dev->rx_tsf_gap_count++;
            }
        }
        dev->rx_last_data_tsfl = slot.tsfl;
        dev->rx_last_data_tsfl_valid = true;
    }
    const uint32_t slot_tsfl = slot.tsfl;
    const uint64_t slot_enq = slot.enq_us;
    dev->rx_dropped += dev->rxq->push(slot, data);
    if (slot_tsfl) {
        uint32_t seq = __atomic_load_n(&dev->rx_tsf_seq, __ATOMIC_RELAXED);
        __atomic_store_n(&dev->rx_tsf_seq, seq + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&dev->last_rx_tsfl, slot_tsfl, __ATOMIC_RELAXED);
        __atomic_store_n(&dev->last_rx_host_us, slot_enq, __ATOMIC_RELAXED);
        __atomic_store_n(&dev->have_rx_tsf, true, __ATOMIC_RELAXED);
        __atomic_store_n(&dev->rx_tsf_seq, seq + 2u, __ATOMIC_RELEASE);
    }
    if (dev->rxq->size() > dev->rxq_max_depth)
        dev->rxq_max_depth = static_cast<uint32_t>(dev->rxq->size());
}

rtw_err_t raw_set_monitor(void *priv, bool on) {
    (void)priv;
    (void)on;
    /* The devourer Jaguar3 backend is already in monitor RX/TX mode after
     * InitWrite; there is no separate monitor toggle. */
    return RTW_OK;
}

void set_data_rate_for(rtl8822cu_dev *dev, uint8_t channel, uint8_t width_mhz);

rtw_err_t raw_set_channel(void *priv, uint16_t freq_mhz, uint8_t width_mhz) {
    auto *dev = static_cast<rtl8822cu_dev *>(priv);
    if (!dev || !dev->radio)
        return RTW_EINVAL;
    int channel = devourer::freq_to_chan(freq_mhz);
    if (channel <= 0 || channel > 253)
        return RTW_EINVAL;
    try {
        dev->radio->SetMonitorChannel(SelectedChannel{
            static_cast<uint8_t>(channel), 0,
            width_from_mhz(width_mhz ? width_mhz : 20), 0 });
        set_data_rate_for(dev, static_cast<uint8_t>(channel),
                          width_mhz ? width_mhz : 20);
    } catch (const std::exception &e) {
        dev->logger->warn("SetMonitorChannel({}) failed: {}", channel, e.what());
        return RTW_EIO;
    } catch (...) {
        return RTW_EIO;
    }
    return RTW_OK;
}

uint64_t host_monotonic_us() {
    return (uint64_t)ktime_get() / 1000ull;
}

rtw_err_t raw_get_tsf(void *priv, uint64_t *tsf_us) {
    auto *dev = static_cast<rtl8822cu_dev *>(priv);
    if (!dev || !dev->radio || !tsf_us)
        return RTW_EINVAL;
    uint64_t now = host_monotonic_us();
    /* Prefer the RX descriptor 1 MHz clock: awdl_sched_learn stamps peer
     * timing from RxAtrib.tsfl and the main loop calls get_tsf() every
     * iteration. Seqlock read avoids the per-50ms EP0 ReadTsf() control
     * transfer that used to block the main thread ~1.5 ms at a time. */
    for (;;) {
        uint32_t s1 = __atomic_load_n(&dev->rx_tsf_seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u)
            continue;
        if (!__atomic_load_n(&dev->have_rx_tsf, __ATOMIC_RELAXED))
            break;
        uint32_t tsfl = __atomic_load_n(&dev->last_rx_tsfl,
                                        __ATOMIC_RELAXED);
        uint64_t host = __atomic_load_n(&dev->last_rx_host_us,
                                        __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&dev->rx_tsf_seq, __ATOMIC_RELAXED);
        if (s1 != s2)
            continue;
        uint64_t elapsed = now >= host ? now - host : 0;
        *tsf_us = static_cast<uint64_t>(tsfl) + elapsed;
        return RTW_OK;
    }
    /* No RX frame yet: cache hardware port TSF for 50 ms; the AWDL main loop
     * polls every ~10 ms and hammering EP0 alongside RX/BT wedges slow USB. */
    if (dev->have_tsf && now >= dev->last_tsf_host_us &&
        now - dev->last_tsf_host_us < 50000) {
        *tsf_us = dev->last_tsf_us + (now - dev->last_tsf_host_us);
        return RTW_OK;
    }
    if (now >= dev->last_tsf_try_us && now - dev->last_tsf_try_us < 50000) {
        if (dev->have_tsf) {
            *tsf_us = dev->last_tsf_us + (now - dev->last_tsf_host_us);
            return RTW_OK;
        }
        return RTW_EIO;
    }
    dev->last_tsf_try_us = now;
    try {
        uint64_t v = dev->radio->ReadTsf();
        dev->last_tsf_us = v;
        dev->last_tsf_host_us = now;
        dev->have_tsf = true;
        *tsf_us = v;
    } catch (...) {
        if (dev->have_tsf) {
            dev->last_tsf_us += now >= dev->last_tsf_host_us
                                    ? now - dev->last_tsf_host_us : 0;
            dev->last_tsf_host_us = now;
            *tsf_us = dev->last_tsf_us;
            return RTW_OK;
        }
        return RTW_EIO;
    }
    return RTW_OK;
}

void set_data_rate_for(rtl8822cu_dev *dev, uint8_t channel, uint8_t width_mhz) {
    if (!dev)
        return;
    if (channel > 14 && width_mhz >= 80) {
        devourer::TxMode m{};
        m.mode = devourer::TxMode::Mode::VHT;
        m.vht_nss = dev->data_nss ? dev->data_nss : 1;
        m.vht_mcs = dev->data_mcs <= 9 ? dev->data_mcs : 9;
        m.bw_mhz = 80;
        m.sgi = true;
        m.ldpc = true;
        dev->data_tx_mode = m;
        dev->data_tx_mode_enabled = true;
    } else if (channel > 14 && width_mhz >= 40) {
        devourer::TxMode m{};
        m.mode = devourer::TxMode::Mode::HT;
        m.ht_mcs = 7;
        m.bw_mhz = 40;
        m.sgi = true;
        m.ldpc = true;
        dev->data_tx_mode = m;
        dev->data_tx_mode_enabled = true;
    } else {
        dev->data_tx_mode_enabled = false;
    }
}

bool is_unicast_data_frame(const void *frame, uint32_t len) {
    if (!frame || len < 24)
        return false;
    const uint8_t *f = static_cast<const uint8_t *>(frame);
    if ((f[0] & 0x0cu) != 0x08u)
        return false;
    static const uint8_t zero[6] = {};
    if (f[4] & 1u)
        return false;
    return std::memcmp(f + 4, zero, 6) != 0;
}

rtw_err_t raw_tx_frame(void *priv, const void *frame, uint32_t len,
                       uint32_t flags) {
    auto *dev = static_cast<rtl8822cu_dev *>(priv);
    if (!dev || !dev->radio || !frame || !len)
        return RTW_EINVAL;
    (void)flags;
    try {
        const devourer::TxMode &mode =
            (dev->data_tx_mode_enabled &&
             is_unicast_data_frame(frame, len))
                ? dev->data_tx_mode
                : dev->tx_mode;
        std::vector<uint8_t> packet = devourer::build_stream_radiotap(mode, false);
        const uint8_t *p = static_cast<const uint8_t *>(frame);
        packet.insert(packet.end(), p, p + len);
        auto tag = dev->radio->NextTxReportTag();
        uint64_t submit_us = host_monotonic_us();
        if (tag) {
            std::lock_guard<std::mutex> lk(dev->txr_mu);
            dev->txr_submit_us[*tag] = submit_us;
            dev->txr_tag_kind[*tag] = 1; /* single/management frame */
        }
        if (!dev->radio->send_packet(packet.data(), packet.size()))
            return RTW_EIO;
    } catch (const std::exception &e) {
        dev->logger->warn("tx_frame failed: {}", e.what());
        return RTW_EIO;
    } catch (...) {
        return RTW_EIO;
    }
    return RTW_OK;
}

rtw_err_t raw_tx_ampdu(void *priv, const void *ampdu, uint32_t len,
                       uint32_t flags) {
    auto *dev = static_cast<rtl8822cu_dev *>(priv);
    if (!dev || !dev->radio || !ampdu || !len)
        return RTW_EINVAL;
    (void)flags;
    struct awdl_mpdu mp[32];
    int n = awdl_ampdu_unpack(static_cast<const uint8_t *>(ampdu), len, mp, 32);
    if (n <= 0)
        return RTW_EINVAL;
    try {
        std::vector<std::vector<uint8_t>> packets;
        std::vector<TxPacketView> views;
        packets.reserve(static_cast<size_t>(n));
        views.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; i++) {
            std::vector<uint8_t> pkt =
                devourer::build_stream_radiotap(dev->tx_mode, false);
            const uint8_t *p = mp[i].data;
            pkt.insert(pkt.end(), p, p + mp[i].len);
            packets.push_back(std::move(pkt));
        }
        for (auto &pkt : packets)
            views.push_back(TxPacketView{ pkt.data(), pkt.size() });
        size_t sent = dev->radio->send_packets(views.data(), views.size());
        if (sent == 0)
            return RTW_EIO;
    } catch (const std::exception &e) {
        dev->logger->warn("tx_ampdu failed: {}", e.what());
        return RTW_EIO;
    } catch (...) {
        return RTW_EIO;
    }
    return RTW_OK;
}

struct rtw_raw_backend make_raw_backend(rtl8822cu_dev *dev) {
    struct rtw_raw_backend b{};
    b.priv = dev;
    b.set_monitor = raw_set_monitor;
    b.set_channel = raw_set_channel;
    b.get_tsf = raw_get_tsf;
    b.tx_frame = raw_tx_frame;
    b.tx_ampdu = raw_tx_ampdu;
    return b;
}

} // namespace

extern "C" struct rtl8822cu_dev *rtl8822cu_dev_open(
    const struct rtl8822cu_dev_config *cfg, char *err, size_t err_cap) {
    struct rtl8822cu_dev_config def{};
    if (!cfg) {
        def.channel = 6;
        def.width_mhz = 20;
        def.tx_mode = "6M";
        def.enable_rx = true;
        cfg = &def;
    }
    uint16_t vid = cfg->vid ? cfg->vid : kDefaultVid;
    uint16_t pid = cfg->pid ? cfg->pid : kDefaultPid;
    uint8_t channel = cfg->channel ? cfg->channel : 6;
    uint8_t width_mhz = cfg->width_mhz ? cfg->width_mhz : 20;
    const char *tx_spec = (cfg->tx_mode && *cfg->tx_mode) ? cfg->tx_mode : "6M";
    int retry_limit = cfg->retry_limit > 0 ? cfg->retry_limit : 7;

    Logger_t logger = make_logger(cfg->log_level);
    int tx_report = cfg->tx_report > 0 ? cfg->tx_report : 0;
    if (tx_report > 32)
        tx_report = 32;
    const char *repenv = getenv("AIRDROP_TX_REPORT");
    if (!tx_report && repenv)
        tx_report = atoi(repenv);
    /* Diagnostics consume reports through the sink below; keep the JSON
     * event stream off the serial console. */
    logger->events().disable();
    auto *dev = new rtl8822cu_dev(logger);
    if (cfg->enable_rx) {
        dev->rxq.reset(new (std::nothrow) rtl8822cu_dev::RxRing);
        if (!dev->rxq) {
            set_err(err, err_cap, "cannot allocate Wi-Fi RX ring");
            delete dev;
            return nullptr;
        }
    }
    const char *nssenv = getenv("AIRDROP_TX_NSS");
    if (nssenv && atoi(nssenv) >= 1 && atoi(nssenv) <= 2)
        dev->data_nss = (uint8_t)atoi(nssenv);
    if (cfg->data_rate_set && cfg->data_mcs <= 9)
        dev->data_mcs = cfg->data_mcs;
    const char *mcsenv = getenv("AIRDROP_TX_MCS");
    if (mcsenv && atoi(mcsenv) >= 0 && atoi(mcsenv) <= 9)
        dev->data_mcs = (uint8_t)atoi(mcsenv);
    dev->tx_mode = devourer::parse_tx_mode_str(tx_spec);
    if (width_mhz == 40 || width_mhz == 80)
        dev->tx_mode.bw_mhz = width_mhz;
    set_data_rate_for(dev, channel, width_mhz);

    devourer::DeviceConfig dcfg;
    dev->keep_corrupted = cfg->rx_keep_corrupted ||
        getenv("AIRDROP_RX_KEEP_CORRUPTED") != nullptr;
    dcfg.rx.enable_with_tx = cfg->enable_rx;
    /* Only accept FCS/ICV-failed frames into the host when the caller asks
     * for it (diagnostics or MAC loopback, whose own frames carry corrupted
     * flags).  In normal RX, leaving RCR ACRC32/AICV set makes the WMAC accept
     * (and ACK) bad-FCS MPDUs and then the host drops them, producing
     * permanent 802.11 sequence holes that TCP can only repair end-to-end.
     * Keeping RCR strict lets the sender retransmit at the MAC layer. */
    dcfg.rx.keep_corrupted = dev->keep_corrupted;
    /* Drop ACK/BA control frames in the driver parse loop: they are diagnostic
     * only (autonomous hardware ACK/BA), ~35% of received frames on 8822CU. */
    dcfg.rx.skip_ack_ba = true;
    /* Match the vendor USB2.0 RX-DMA aggregation default (size 5 / ~20 KiB,
     * timeout 0x20) and the 8852CU 32 KiB URB ring; 16 KiB URBs truncate/span
     * larger aggregates across USB transfers and break the next_offset walk. */
    int rx_agg_size = (cfg->rx_agg_size >= 1 && cfg->rx_agg_size <= 5)
                          ? cfg->rx_agg_size
                          : 5;
    dcfg.rx.rxagg_size = rx_agg_size;
    dcfg.rx.urb_bytes = 32768;
    if (cfg->rx_agg_timeout >= 1 && cfg->rx_agg_timeout <= 0x20)
        dcfg.rx.rxagg_timeout = cfg->rx_agg_timeout;
    dcfg.tx.retry_limit = retry_limit;
    dcfg.tx.timeout_ms = 50;
    dcfg.tx.usb_agg_max = 4;
    dcfg.tx.report = tx_report;
    /* Async bulk-IN URB ring (like the 8852CU path): the daemon passes
     * --rx-workers 1 for the old sync loop, so default the ring depth to 8
     * (devourer's Jaguar3 default) and only honour an explicit >1 value. */
    int rx_urbs = 8;
    if (cfg->rx_urbs > 1 && cfg->rx_urbs <= 64)
        rx_urbs = cfg->rx_urbs;
    const char *urbenv = getenv("AIRDROP_RX_URBS");
    if (urbenv && atoi(urbenv) >= 1 && atoi(urbenv) <= 64)
        rx_urbs = atoi(urbenv);
    dcfg.rx.urbs = rx_urbs;

    try {
        printf("[wifi] create transport\n");
        auto transport = std::make_shared<devourer::MelisTransport>(logger, cfg->rx_notify);
        dev->transport = transport;
        {
            const devourer::UsbLinkInfo ui = transport->usb_info();
            printf("[wifi] TX bulk-OUT eps=%u:", (unsigned)ui.bulk_out_eps.size());
            for (uint8_t ep : ui.bulk_out_eps)
                printf(" 0x%02x", ep);
            printf(" (queue-routed)\n");
        }
        printf("[wifi] create adapter\n");
        RtlAdapter adapter(transport, logger, dcfg);
        printf("[wifi] create radio\n");
        auto *radio = new RtlJaguar3Device(adapter, logger,
                                           jaguar3::ChipVariant::C8822C, dcfg);
        printf("[wifi] radio created, txmode\n");
        dev->radio = radio;
        dev->radio->SetTxMode(dev->tx_mode);
        printf("[wifi] InitWrite ch=%u bw=%u\n", channel, width_mhz);
        dev->radio->InitWrite(SelectedChannel{
            channel, 0, width_from_mhz(width_mhz), 0 });
        dev->radio->SetTxReportSink([dev](const devourer::TxReport &r) {
            if (!r.valid)
                return;
            std::lock_guard<std::mutex> lk(dev->txr_mu);
            dev->txr_reports++;
            uint8_t kind = dev->txr_tag_kind[r.sw_define] & 3u;
            if (r.state == 0) {
                dev->txr_ok++;
                dev->txr_ok_kind[kind]++;
                dev->txr_ok_rate_hist[r.final_rate & 0x7f]++;
            } else {
                dev->txr_drop++;
                dev->txr_drop_kind[kind]++;
                dev->txr_drop_rate_hist[r.final_rate & 0x7f]++;
            }
            dev->txr_retries_sum += r.data_retries;
            if (r.data_retries > dev->txr_retries_max)
                dev->txr_retries_max = r.data_retries;
            dev->txr_rate_hist[r.final_rate & 0x7f]++;
            uint64_t sub = dev->txr_submit_us[r.sw_define];
            uint64_t now = host_monotonic_us();
            if (sub && now >= sub) {
                uint64_t d = now - sub;
                dev->txr_lat_count++;
                dev->txr_lat_sum_us += d;
                if (d > dev->txr_lat_max_us)
                    dev->txr_lat_max_us = d;
                unsigned lb = d <= 1000 ? 0 : d <= 5000 ? 1 :
                              d <= 20000 ? 2 : d <= 65000 ? 3 : 4;
                dev->txr_lat_hist[lb]++;
            }
        });
        printf("[wifi] InitWrite done\n");
    } catch (const std::exception &e) {
        char msg[256];
        std::snprintf(msg, sizeof(msg), "RTL8822CU bring-up failed: %s", e.what());
        set_err(err, err_cap, msg);
        delete dev;
        return nullptr;
    } catch (...) {
        set_err(err, err_cap, "RTL8822CU bring-up failed (unknown exception)");
        delete dev;
        return nullptr;
    }

    if (cfg->enable_rx) {
        dev->stop_event.store(false);
        dev->rx_running.store(true);
        dev->rx_thread = std::thread([dev] {
            try {
                dev->radio->StartRxLoop([dev](const Packet &p) {
                    enqueue_rx(dev, p);
                });
            } catch (const std::exception &e) {
                dev->logger->warn("RX loop stopped: {}", e.what());
            } catch (...) {
                dev->logger->warn("RX loop stopped (unknown)");
            }
            dev->rx_running.store(false);
        });
        dev->threads_started = true;
    }
    return dev;
}

extern "C" void rtl8822cu_dev_close(struct rtl8822cu_dev *dev) {
    if (!dev)
        return;
    if (dev->radio)
        dev->radio->StopRxLoop();
    if (dev->rx_thread.joinable())
        dev->rx_thread.join();
    dev->stop_event.store(true);
    if (dev->event_thread.joinable())
        dev->event_thread.join();
    delete dev->radio;
    dev->radio = nullptr;
    delete dev;
}

extern "C" int rtl8822cu_dev_bind_raw(struct rtl8822cu_dev *dev) {
    if (!dev || !dev->radio)
        return -1;
    dev->raw_backend = make_raw_backend(dev);
    dev->raw_bound = rtl8822cu_raw_bind(&dev->raw_backend) == RTW_OK;
    return dev->raw_bound ? 0 : -1;
}

extern "C" void rtl8822cu_dev_set_rx(struct rtl8822cu_dev *dev,
                                     rtl8822cu_rx_cb cb, void *ctx) {
    if (!dev)
        return;
    std::lock_guard<std::mutex> lk(dev->rx_mu);
    dev->rx_cb = cb;
    dev->rx_ctx = ctx;
}

extern "C" int rtl8822cu_dev_poll(struct rtl8822cu_dev *dev) {
    if (!dev)
        return -1;
    if (!dev->rxq)
        return 0;
    int delivered = 0;
    uint64_t frames_done = 0;
    uint64_t delay_sum = 0;
    uint64_t delay_max = 0;
    const uint64_t poll_now = host_monotonic_us();
    for (uint32_t i = 0; i < kMaxPollFrames; i++) {
        RxSlot slot;
        const uint8_t *frame = nullptr;
        if (!dev->rxq->peek(slot, &frame))
            break;
        uint64_t delay = poll_now >= slot.enq_us ? poll_now - slot.enq_us : 0;
        frames_done++;
        delay_sum += delay;
        if (delay > delay_max)
            delay_max = delay;
        rtl8822cu_rx_cb cb = dev->rx_cb;
        void *ctx = dev->rx_ctx;
        if (cb) {
            cb(frame, slot.len, slot.rssi, slot.tsfl,
               slot.rate, slot.bw, slot.ampdu, ctx);
            delivered++;
        }
        dev->rxq->consume();
    }
    if (frames_done) {
        dev->poll_frames += frames_done;
        dev->poll_delay_sum_us += delay_sum;
        if (delay_max > dev->poll_delay_max_us)
            dev->poll_delay_max_us = delay_max;
    }
    return delivered;
}

extern "C" uint32_t rtl8822cu_dev_rx_dropped(struct rtl8822cu_dev *dev) {
    if (!dev)
        return 0;
    std::lock_guard<std::mutex> lk(dev->rx_mu);
    return dev->rx_dropped;
}

extern "C" int rtl8822cu_dev_get_mac(struct rtl8822cu_dev *dev,
                                     uint8_t out[6]) {
    if (!dev || !dev->radio || !out)
        return -1;
    try {
        return dev->radio->GetPermanentMacAddress(out) ? 0 : -1;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_get_info(struct rtl8822cu_dev *dev,
                                      struct rtl8822cu_dev_info *out) {
    if (!dev || !dev->radio || !out)
        return -1;
    std::memset(out, 0, sizeof(*out));
    devourer::AdapterCaps caps = dev->radio->GetAdapterCaps();
    std::snprintf(out->chip_name, sizeof(out->chip_name), "%s",
                  caps.chip_name ? caps.chip_name : "");
    std::snprintf(out->marketing_names, sizeof(out->marketing_names), "%s",
                  caps.marketing_names ? caps.marketing_names : "");
    /* The 8822C EFUSE MAC walk is thousands of control reads (~10 s), so do
     * it on demand through rtl8822cu_dev_get_mac() rather than on every open. */
    out->has_mac = false;
    SelectedChannel ch = dev->radio->GetSelectedChannel();
    out->channel = ch.Channel;
    out->width_mhz = mhz_from_width(ch.ChannelWidth);
    out->rx_running = dev->rx_running.load();
    return 0;
}

extern "C" int rtl8822cu_dev_get_tsf(struct rtl8822cu_dev *dev,
                                     uint64_t *tsf_us) {
    if (!dev || !dev->radio || !tsf_us)
        return -1;
    return raw_get_tsf(dev, tsf_us) == RTW_OK ? 0 : -1;
}

extern "C" int rtl8822cu_dev_set_channel(struct rtl8822cu_dev *dev,
                                         uint8_t channel, uint8_t width_mhz) {
    if (!dev || !dev->radio || channel == 0)
        return -1;
    try {
        uint8_t w = width_mhz ? width_mhz : 20;
        dev->radio->SetMonitorChannel(SelectedChannel{
            channel, 0, width_from_mhz(w), 0 });
        set_data_rate_for(dev, channel, w);
    } catch (...) {
        return -1;
    }
    return 0;
}

extern "C" int rtl8822cu_dev_tx_frame(struct rtl8822cu_dev *dev,
                                      const void *frame, uint32_t len) {
    return raw_tx_frame(dev, frame, len, 0) == RTW_OK ? 0 : -1;
}

extern "C" int rtl8822cu_dev_tx_frames(struct rtl8822cu_dev *dev,
                                         const void *const *frames,
                                         const uint32_t *lens, int count) {
    if (!dev || !dev->radio || !frames || !lens || count <= 0)
        return -1;
    /* Keep in step with apps/airdropd main.c TX_BATCH_MAX (32).  The old
     * 16-frame clamp silently dropped the tail of every larger TX batch:
     * bridge_tx_flush() passed up to 32 frames, got sent<=16 back and counted
     * the remainder as g_tx_fail, causing massive TCP retransmits and a failed
     * D1s -> iPhone AirDrop upload. */
    if (count > 32)
        count = 32;
    try {
        std::vector<std::vector<uint8_t>> packets;
        std::vector<TxPacketView> views;
        packets.reserve(static_cast<size_t>(count));
        views.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; i++) {
            if (!frames[i] || !lens[i])
                break;
            const devourer::TxMode &mode =
                (dev->data_tx_mode_enabled &&
                 is_unicast_data_frame(frames[i], lens[i]))
                    ? dev->data_tx_mode
                    : dev->tx_mode;
            std::vector<uint8_t> pkt =
                devourer::build_stream_radiotap(mode, false);
            const uint8_t *p = static_cast<const uint8_t *>(frames[i]);
            pkt.insert(pkt.end(), p, p + lens[i]);
            packets.push_back(std::move(pkt));
        }
        if (packets.empty())
            return 0;
        for (auto &pkt : packets)
            views.push_back(TxPacketView{ pkt.data(), pkt.size() });
        if (auto base_tag = dev->radio->NextTxReportTag()) {
            uint64_t submit_us = host_monotonic_us();
            std::lock_guard<std::mutex> lk(dev->txr_mu);
            for (size_t i = 0; i < packets.size(); i++) {
                uint8_t tag = static_cast<uint8_t>((*base_tag + i) & 0xffu);
                dev->txr_submit_us[tag] = submit_us;
                dev->txr_tag_kind[tag] = 2; /* bridge TX batch (TCP ACK) */
            }
        }
        size_t sent = dev->radio->send_packets(views.data(), views.size());
        return static_cast<int>(sent);
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_tx_report_stats(
    struct rtl8822cu_dev *dev, struct rtl8822cu_dev_tx_report_stats *out) {
    if (!dev || !out)
        return -1;
    std::lock_guard<std::mutex> lk(dev->txr_mu);
    std::memset(out, 0, sizeof(*out));
    out->reports = dev->txr_reports;
    out->ok = dev->txr_ok;
    out->drop = dev->txr_drop;
    out->ok_bridge = dev->txr_ok_kind[2];
    out->drop_bridge = dev->txr_drop_kind[2];
    out->ok_single = dev->txr_ok_kind[1];
    out->drop_single = dev->txr_drop_kind[1];
    out->retries_sum = dev->txr_retries_sum;
    out->retries_max = dev->txr_retries_max;
    std::memcpy(out->final_rate_hist, dev->txr_rate_hist,
                sizeof(out->final_rate_hist));
    std::memcpy(out->ok_rate_hist, dev->txr_ok_rate_hist,
                sizeof(out->ok_rate_hist));
    std::memcpy(out->drop_rate_hist, dev->txr_drop_rate_hist,
                sizeof(out->drop_rate_hist));
    out->lat_count = dev->txr_lat_count;
    out->lat_sum_us = dev->txr_lat_sum_us;
    out->lat_max_us = dev->txr_lat_max_us;
    std::memcpy(out->lat_hist, dev->txr_lat_hist, sizeof(out->lat_hist));
    return 0;
}

extern "C" int rtl8822cu_dev_rx_agg_stats(struct rtl8822cu_dev *dev,
                                          uint64_t *frames, uint64_t *paggr,
                                          uint64_t *ppdus, uint32_t *max_run) {
    if (!dev)
        return -1;
    std::lock_guard<std::mutex> lk(dev->rx_mu);
    if (frames) *frames = dev->rx_frames_total;
    if (paggr) *paggr = dev->rx_paggr_total;
    if (ppdus) *ppdus = dev->rx_ppdu_total;
    if (max_run) *max_run = dev->rx_ppdu_run_max;
    return 0;
}

extern "C" void rtl8822cu_dev_set_rx_data_filter(
    struct rtl8822cu_dev *dev, const uint8_t mac[6]) {
    if (!dev || !mac)
        return;
    std::lock_guard<std::mutex> lk(dev->rx_mu);
    std::memcpy(dev->rx_data_filter, mac, 6);
    dev->rx_data_filter_set = true;
}

extern "C" int rtl8822cu_dev_rx_timing_stats(
    struct rtl8822cu_dev *dev, struct rtl8822cu_dev_rx_timing *out) {
    if (!dev || !out)
        return -1;
    std::lock_guard<std::mutex> lk(dev->rx_mu);
    std::memset(out, 0, sizeof(*out));
    out->data_frames = dev->rx_data_frames;
    out->data_bytes = dev->rx_data_bytes;
    for (int i = 0; i < 8; i++)
        out->gap_hist[i] = dev->rx_gap_hist[i];
    out->gap_total_us = dev->rx_gap_total_us;
    out->gap_max_us = dev->rx_gap_max_us;
    out->gap_count = dev->rx_gap_count;
    for (int i = 0; i < 8; i++)
        out->tsf_gap_hist[i] = dev->rx_tsf_gap_hist[i];
    out->tsf_gap_total_us = dev->rx_tsf_gap_total_us;
    out->tsf_gap_max_us = dev->rx_tsf_gap_max_us;
    out->tsf_gap_count = dev->rx_tsf_gap_count;
    out->poll_frames = dev->poll_frames;
    out->poll_delay_sum_us = dev->poll_delay_sum_us;
    out->poll_delay_max_us = dev->poll_delay_max_us;
    out->q_drops = dev->rx_dropped;
    out->q_max_depth = dev->rxq_max_depth;
    out->crc_errs = dev->rx_crc_errs;
    out->icv_errs = dev->rx_icv_errs;
    out->crc_data = dev->rx_crc_data;
    out->crc_self = dev->rx_crc_self;
    out->crc_long = dev->rx_crc_long;
    out->tsf_regress = dev->rx_tsf_regress;
    for (int i = 0; i < 8; i++)
        out->data_ppdu_hist[i] = dev->rx_data_ppdu_hist[i];
    out->signal_count = dev->rx_signal_count;
    out->rssi_sum = dev->rx_rssi_sum;
    out->snr_count = dev->rx_snr_count;
    out->snr_sum = dev->rx_snr_sum;
    out->rssi_min = dev->rx_rssi_min;
    out->rssi_max = dev->rx_rssi_max;
    out->snr_min = dev->rx_snr_min;
    out->snr_max = dev->rx_snr_max;
    if (dev->transport)
        dev->transport->rx_usb_stats(&out->usb_rx_ok, &out->usb_rx_bytes,
                                     &out->usb_rx_max_len, &out->usb_rx_timeouts,
                                     &out->usb_rx_errs);
    return 0;
}

extern "C" int rtl8822cu_dev_tx_inflight(struct rtl8822cu_dev *dev,
                                          uint32_t *out) {
    if (!dev || !dev->radio || !out)
        return -1;
    try {
        *out = dev->radio->GetTxStats().inflight;
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_tx_stats(struct rtl8822cu_dev *dev,
                                       uint64_t *submitted, uint64_t *failed,
                                       uint32_t *inflight) {
    if (!dev || !dev->radio)
        return -1;
    try {
        devourer::TxStats st = dev->radio->GetTxStats();
        if (submitted) *submitted = st.submitted;
        if (failed) *failed = st.failed;
        if (inflight) *inflight = st.inflight;
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_get_cca(struct rtl8822cu_dev *dev,
                                    bool *primary_disabled,
                                    bool *edcca_disabled) {
    if (!dev || !dev->radio || !primary_disabled || !edcca_disabled)
        return -1;
    auto *rtl = dev->radio;
    if (!rtl || !rtl->GetCcaGates(*primary_disabled, *edcca_disabled))
        return -1;
    return 0;
}

extern "C" int rtl8822cu_dev_set_cca(struct rtl8822cu_dev *dev,
                                    bool primary_disabled,
                                    bool edcca_disabled) {
    if (!dev || !dev->radio)
        return -1;
    auto *rtl = dev->radio;
    if (!rtl)
        return -1;
    return rtl->SetCcaGates(primary_disabled, edcca_disabled) ? 0 : -1;
}

extern "C" int rtl8822cu_dev_set_tx_power_offset(struct rtl8822cu_dev *dev,
                                                  int qdb) {
    if (!dev || !dev->radio)
        return -1;
    return dev->radio->SetTxPowerOffsetQdb(qdb);
}

extern "C" int rtl8822cu_dev_set_ack_responder(struct rtl8822cu_dev *dev,
                                                  const uint8_t mac[6]) {
    if (!dev || !dev->radio || !mac)
        return -1;
    devourer::MacAddr m;
    std::memcpy(m.bytes.data(), mac, 6);
    try {
        return dev->radio->SetAckResponder(m) ? 0 : -1;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_accept_block_ack(
    struct rtl8822cu_dev *dev, const uint8_t own[6], const uint8_t peer[6],
    uint8_t tid, uint16_t ssn, uint16_t win) {
    (void)peer;
    if (!dev || !dev->radio || !own)
        return -1;
    try {
        devourer::AdapterCaps caps = dev->radio->GetAdapterCaps();
        if (!caps.ack_responder_ok || !caps.blockack_rx_ok) {
            printf("[wifi] Jaguar3: hardware BlockAck responder unsupported\n");
            return -1;
        }
        /* devourer ack::verify(): net_type AP (0x0102[1:0]==3) and
         * MACID 0x0610/0x0614 == own. Read back directly so a failed
         * SetAckResponder can never accept ADDBA with no hardware BA. */
        uint32_t nt = dev->radio->ReadMacReg32(0x0102);
        uint32_t lo = dev->radio->ReadMacReg32(0x0610);
        uint32_t hi = dev->radio->ReadMacReg32(0x0614);
        uint32_t want_lo = (uint32_t)own[0] | ((uint32_t)own[1] << 8) |
                           ((uint32_t)own[2] << 16) |
                           ((uint32_t)own[3] << 24);
        uint32_t want_hi = (uint32_t)own[4] | ((uint32_t)own[5] << 8);
        if ((nt & 3u) != 3u || lo != want_lo || (hi & 0xffffu) != want_hi) {
            printf("[wifi] Jaguar3: hardware BlockAck responder not armed "
                   "(net_type=0x%x macid=%02x:%02x:%02x:%02x:%02x:%02x)\n",
                   (unsigned)nt, (unsigned)(lo & 0xff), (unsigned)((lo >> 8) & 0xff),
                   (unsigned)((lo >> 16) & 0xff), (unsigned)((lo >> 24) & 0xff),
                   (unsigned)(hi & 0xff), (unsigned)((hi >> 8) & 0xff));
            return -1;
        }
        printf("[wifi] Jaguar3: hardware BlockAck responder verified "
               "own=%02x:%02x:%02x:%02x:%02x:%02x tid=%u ssn=%u win=%u "
               "(MACID+net_type; no BA CAM entry needed)\n",
               own[0], own[1], own[2], own[3], own[4], own[5],
               (unsigned)tid, (unsigned)ssn, (unsigned)win);
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_read_reg32(struct rtl8822cu_dev *dev,
                                        uint16_t reg, uint32_t *out) {
    if (!dev || !dev->radio || !out)
        return -1;
    try {
        uint32_t v = dev->radio->ReadMacReg32(reg);
        if (v == 0xffffffffu)
            return -1;
        *out = v;
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_rx_err_stats(
    struct rtl8822cu_dev *dev, struct rtl8822cu_dev_rx_err_stats *out,
    bool reset) {
    if (!dev || !dev->radio || !out)
        return -1;
    RtlJaguar3Device::RxErrStats st{};
    auto *radio = static_cast<RtlJaguar3Device *>(dev->radio);
    if (!radio->ReadRxErrStats(st, reset))
        return -1;
    out->cck_ok = st.cck_ok;
    out->ofdm_ok = st.ofdm_ok;
    out->ht_ok = st.ht_ok;
    out->vht_ok = st.vht_ok;
    out->cck_err = st.cck_err;
    out->ofdm_err = st.ofdm_err;
    out->ht_err = st.ht_err;
    out->vht_err = st.vht_err;
    out->cck_fa = st.cck_fa;
    out->ofdm_fa = st.ofdm_fa;
    out->ht_fa = st.ht_fa;
    out->drop = st.drop;
    return 0;
}

extern "C" int rtl8822cu_dev_set_ampdu_mode(struct rtl8822cu_dev *dev,
                                            bool enabled, uint8_t max_num,
                                            bool no_ack) {
    if (!dev || !dev->radio)
        return -1;
    devourer::AmpduMode m;
    m.enabled = enabled;
    m.tid = 0;
    if (max_num == 0 || max_num > 0x1f)
        max_num = 16;
    m.max_num = max_num;
    m.density = 7;
    m.no_ack = no_ack;
    m.max_time = 0x20;
    m.clear_burst_mode = true;
    try {
        return dev->radio->SetAmpduMode(m) ? 0 : -1;
    } catch (...) {
        return -1;
    }
}

extern "C" int rtl8822cu_dev_set_mac_loopback(struct rtl8822cu_dev *dev,
                                               bool enable) {
    if (!dev || !dev->radio)
        return -1;
    auto *rtl = dev->radio;
    if (!rtl)
        return -1;
    return rtl->SetMacLoopback(enable) ? 0 : -1;
}
