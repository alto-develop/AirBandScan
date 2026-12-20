// Abstract SDR source interface (RTL-SDR, rtl_tcp, Airspy, Airspy HF+, SDRplay, HackRF, PlutoSDR, IQ WAV).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct SdrDeviceInfo
{
    int index = 0;
    std::string name;
    std::string serial;
};

// Index of the device with exactly this serial number, -1 when it is absent.
// "31" must not match "00000031": cheap dongles often differ only by digits.
inline int findDeviceBySerial(const std::vector<SdrDeviceInfo>& list, const std::string& serial)
{
    for (const auto& d : list)
        if (d.serial == serial) return d.index;
    return -1;
}

// Called from the SDR read thread with interleaved float IQ (I,Q pairs),
// already converted to [-1,1] and DC-blocked.
using SdrSampleCb = std::function<void(const float* iq, int nComplex)>;

class SdrSource
{
public:
    virtual ~SdrSource() = default;

    virtual std::vector<SdrDeviceInfo> listDevices() = 0;

    // Configuration (applied on start; some apply live while running).
    virtual void setCenterFreq(double hz) = 0;
    virtual void setSampleRate(double hz) = 0;
    virtual void setGain(double db) = 0;      // <0 => auto/AGC
    virtual void setBiasTee(bool on) = 0;
    virtual void setPpm(double ppm) = 0;
    // SDRplay RSP1A built-in FM broadcast notch filter. No-op elsewhere.
    virtual void setFmNotch(bool on) { (void)on; }
    // SDRplay: set the two gain stages by hand, like IFGR / RFGR in SoapySDR.
    // ifgr = IF gain reduction in dB (20..59, higher = less gain), lnaState = LNA state
    // (0 = most gain; the number of states depends on the model and the band). -1 = derive from setGain().
    virtual void setGainStages(int ifgr, int lnaState) { (void)ifgr; (void)lnaState; }
    virtual void setDcBlock(bool on) { (void)on; }
    // Number of front-end / ADC overload events reported by the device since start (0 if the driver cannot tell).
    virtual uint64_t overloads() const { return 0; }
    // Share of samples at the converter limits (smoothed, 0..1); -1 if the driver cannot tell.
    virtual double clipRatio() const { return -1.0; }
    // Network/URI address (PlutoSDR: "ip:192.168.2.1"). No-op elsewhere.
    virtual void setAddress(const std::string& addr) { (void)addr; }
    // Samples to discard after a retune: driver buffers (network sources need longer).
    virtual double retuneSettleSec() const { return 0.15; }

    virtual double centerFreq() const = 0;
    virtual double sampleRate() const = 0;

    // Lifecycle.
    virtual bool start(int deviceIndex, SdrSampleCb cb, std::string& err) = 0;
    virtual void stop() = 0;
    virtual bool running() const = 0;
};
