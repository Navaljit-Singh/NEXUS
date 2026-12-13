#pragma once

#include <nexus/oms/order.hpp>
#include <nexus/oms/position_manager.hpp>
#include <nexus/risk/risk_manager.hpp>
#include <nexus/core/logger.hpp>
#include <unordered_map>
#include <functional>
#include <atomic>
#include <mutex>
#include <vector>

namespace nexus::oms {

class OrderManager {
public:
    using OnOrderUpdate    = std::function<void(const Order&)>;
    using ExecutionHandler = std::function<void(const Order&, OrderManager&)>;

    explicit OrderManager(nexus::risk::RiskManager& risk_mgr,
                          OnOrderUpdate on_update,
                          ExecutionHandler exec_handler = nullptr);

    void set_execution_handler(ExecutionHandler handler);

    nexus::core::OrderId submit_order(nexus::core::InstrumentId instrument_id,
                                      nexus::core::Side         side,
                                      nexus::core::OrderType    type,
                                      nexus::core::Price        price,
                                      nexus::core::Quantity     qty,
                                      nexus::core::Price        ref_price);

    bool cancel_order(nexus::core::OrderId order_id);

    void set_exchange_order_id(nexus::core::OrderId order_id, std::string exchange_order_id);

    void on_fill(nexus::core::OrderId   order_id,
                 nexus::core::Price     fill_price,
                 nexus::core::Quantity  fill_qty);

    void on_reject(nexus::core::OrderId order_id, std::string reason);

    void mark_cancelled(nexus::core::OrderId order_id);

    // Apply a cumulative exchange snapshot. Fills are applied as a delta.
    void apply_exchange_update(nexus::core::OrderId order_id, const ExchangeOrderUpdate& update);

    [[nodiscard]] std::vector<Order> working_orders() const;

    [[nodiscard]] const Order* find_order(nexus::core::OrderId order_id) const;

    [[nodiscard]] std::size_t open_order_count() const noexcept;

    [[nodiscard]] const PositionManager& position_manager() const noexcept {
        return position_manager_;
    }

private:
    nexus::risk::RiskManager& risk_mgr_;
    OnOrderUpdate             on_update_cb_;
    ExecutionHandler          exec_handler_;
    PositionManager           position_manager_;

    std::unordered_map<nexus::core::OrderId, Order> orders_;
    std::atomic<nexus::core::OrderId>               next_order_id_{1};
    mutable std::mutex                              mutex_;
};

} // namespace nexus::oms
