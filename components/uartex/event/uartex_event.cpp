#include "uartex_event.h"

namespace esphome {
namespace uartex {

static const char *TAG = "uartex.event";

void UARTExEvent::dump_config()
{
#ifdef ESPHOME_LOG_HAS_DEBUG
    log_config(TAG, "Name", uartex_entity_name(*this).c_str());
    uartex_dump_config(TAG);
    for (const auto& matcher : this->matchers_)
    {
        log_config(TAG, matcher.first, &matcher.second);
    }
#endif
}

void UARTExEvent::setup()
{
}

void UARTExEvent::publish(const std::vector<uint8_t>& data)
{
    for (const auto& matcher : this->matchers_)
    {
        if (verify_state(data, &matcher.second))
        {
            this->trigger(matcher.first);
            return;
        }
    }
    optional<std::string> type = get_state_str("lambda", data);
    if (type.has_value() && !type.value().empty())
    {
        this->trigger(type.value());
    }
}

}  // namespace uartex
}  // namespace esphome
