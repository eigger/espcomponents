#pragma once
#include <string>
#include <utility>
#include <vector>
#include "esphome/components/uartex/uartex_device.h"
#include "esphome/components/event/event.h"

namespace esphome {
namespace uartex {

class UARTExEvent : public event::Event, public UARTExDevice
{
public:
    void dump_config() override;
    void add_event_matcher(const char* event_type, state_t state) { this->matchers_.emplace_back(event_type, std::move(state)); }

protected:
    void setup() override;
    // Called for every packet accepted by `state`; triggers on every match (no change detection).
    void publish(const std::vector<uint8_t>& data) override;

    std::vector<std::pair<const char*, state_t>> matchers_{};
};

}  // namespace uartex
}  // namespace esphome
