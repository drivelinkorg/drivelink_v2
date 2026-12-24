#include "mod_imu_i2c/modules.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_imu_i2c/publisher.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <memory>

namespace mod_imu_i2c {
namespace {
// InitFailed stage: bus reference, address claim or an address the model doesn't accept.
constexpr uint32_t kBus = 2;
namespace defs = drivelink::protocol::defs;
namespace d = defs::imu_i2c;

class Imu final : public core::Instance {
public:
    bool start(core::InstanceContext &ctx) override {
        m_instance = ctx.instanceId();
        if (!m_state.bind(ctx) || !ctx.bindParam(d::kBus, &m_bus_ref) ||
            !ctx.bindParam(d::kAddress, &m_address) || !ctx.bindParam(d::kModel, &m_model_id) ||
            !m_publisher.bind(ctx)) {
            return false;
        }
        const auto model = static_cast<uint8_t>(m_model_id);
        m_model.reset(makeModel(model, m_instance, m_bus, m_state));
        if (!m_model) { // the descriptor allows no other value: a programming guard
            ctx.fail(kBus, -1, model);
            return false;
        }
        if (!m_model->addressValid(m_address)) { // before any bus access (imu_i2c/D-28)
            ctx.fail(kBus, -1, m_address);
            return false;
        }
        auto *bus = mod_bus::resolveI2cRegisters(ctx, d::kBus);
        if (!bus) {
            ctx.fail(kBus, -1, m_address);
            return false;
        }
        m_registers = bus;
        m_bus.bind(*bus, m_address);
        InitFailure failure;
        // The first tick sets the budget for the loop's period.
        const auto started = mod_bus::startRegisterClient(*bus, m_address, m_model->budget(0), kBus,
            [this, &failure](uint32_t &stage) {
                failure = {};
                const auto err = m_model->init(failure);
                stage = failure.stage;
                return err;
            });
        if (!started) {
            if (started.stage == kBus) { // a model's init never reports kBus
                ctx.fail(kBus, started.err, m_address);
            } else {
                ctx.fail(started.stage, started.err, failure.arg1);
            }
            return false;
        }
        return true;
    }
    void tick(const core::TickContext &t) override {
        if (t.period_us != m_period_us) { // the loop's rate is live
            m_period_us = t.period_us;
            m_registers->setRegisterBudget(m_address, m_model->budget(m_period_us));
        }
        m_publisher.tick(*m_model, m_state, {t.now_us, t.period_us}, m_instance);
    }
    core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) override {
        return m_model->runAction(id, in, out);
    }
private:
    State m_state;
    SamplePublisher m_publisher;
    mod_bus::I2cRegisters *m_registers = nullptr;
    uint32_t m_bus_ref = 0;
    uint32_t m_period_us = 0;
    uint8_t m_instance = 255;
    uint8_t m_address = 0;
    ModelId m_model_id = ModelId::Bno055;
    mod_bus::I2cRegisterClient m_bus;
    std::unique_ptr<Model> m_model; // after m_bus and m_state, which it references
};
core::Instance *make(const core::InstanceConfig &) { return new Imu; }
}
const core::ModuleType kType{d::kDesc, make};
} // namespace mod_imu_i2c
