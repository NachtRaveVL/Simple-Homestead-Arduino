#include "Terraduino.h"
#include <cassert>
#include <cmath>
#include <iostream>


// A manually advanced 32-bit Arduino clock makes boundary cases exact and repeatable.
static void testActivationAccounting()
{
    hostSetMillis(500);
    Terraduino controller;
    controller.init();
    auto actuator = controller.addValveRelay(5, false);
    assert(actuator);
    actuator->setEnableMode(Terra_EnableMode_InOrder);
    TerraActivationHandle handle = actuator->enableActuator(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1, true);
    actuator->update();
    assert(handle.isActive());
    hostAdvanceMillis(100);
    actuator->update();
    assert(handle.getTimeActive() == 100);
    hostAdvanceMillis(50);
    actuator->update();
    assert(handle.getTimeActive() == 150);
    handle.unset();
    actuator->update();
    hostAdvanceMillis(300);
    actuator->update();
    assert(handle.getTimeActive() == 150);
    assert(!actuator->isEnabled());

    hostSetMillis(UINT32_MAX - 49);
    TerraActivationHandle timed = actuator->enableActuator(Terra_DirectionMode_Forward, 1.0f, 100, true);
    actuator->update();
    hostAdvanceMillis(80); // rollover
    actuator->update();
    assert(timed.getTimeLeft() == 20);
    hostAdvanceMillis(20); // exact expiry
    actuator->update();
    assert(timed.isDone() && !timed.isActive());
    assert(timed.getTimeActive() == 100);
    assert(!actuator->isEnabled());

    // A timed dwell at the head of a serial queue holds the output off, then releases it.
    hostSetMillis(UINT32_MAX - 49);
    auto dwell = actuator->TerraActuator::enableActuator(Terra_DirectionMode_Stop, 0.0f, 100, true);
    auto queued = actuator->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100, true);
    actuator->update();
    assert(dwell.isActive() && !actuator->isEnabled() && !queued.isActive());
    hostAdvanceMillis(80);
    actuator->update();
    assert(dwell.getTimeLeft() == 20 && queued.getTimeLeft() == 100 && !actuator->isEnabled());
    hostAdvanceMillis(20);
    actuator->update();
    assert(dwell.isDone() && dwell.getTimeActive() == 100 && !dwell.isActive());
    assert(queued.isActive() && queued.getTimeLeft() == 100 && actuator->isEnabled());

    // A timed stop can also override an already-energized output.
    actuator->setEnableMode(Terra_EnableMode_Lowest);
    hostAdvanceMillis(25);
    auto pause = actuator->TerraActuator::enableActuator(Terra_DirectionMode_Stop, 0.0f, 50, true);
    actuator->update();
    assert(pause.isActive() && !queued.isActive() && !actuator->isEnabled());
    hostAdvanceMillis(50);
    actuator->update();
    assert(pause.isDone() && pause.getTimeActive() == 50);
    assert(queued.isActive() && queued.getTimeLeft() == 75 && actuator->isEnabled());
    hostAdvanceMillis(75);
    actuator->update();
    assert(queued.isDone() && queued.getTimeActive() == 100 && !actuator->isEnabled());

    // An inactive zero-duration request must not stall a nonzero request.
    auto zero = actuator->TerraActuator::enableActuator(Terra_DirectionMode_Stop, 0.0f, 0, true);
    auto next = actuator->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 10, true);
    actuator->update();
    assert(zero.isDone() && !zero.isActive() && next.isActive() && actuator->isEnabled());
    hostAdvanceMillis(10);
    actuator->update();
    assert(next.isDone() && !actuator->isEnabled());
    hostUseRealMillis();
}

static void testPumpLifecycle()
{
    hostSetMillis(500);
    Terraduino controller;
    controller.init();
    auto source = controller.addWaterReservoir(100.0f);
    auto destination = controller.addWaterReservoir(100.0f);
    auto pump = controller.addPumpRelay(6, false);
    assert(source && destination && pump);
    source->setVolumeUnits(Terra_UnitsType_LiqVolume_Liters);
    destination->setVolumeUnits(Terra_UnitsType_LiqVolume_Liters);
    pump->setFlowRateUnits(Terra_UnitsType_LiqFlowRate_LitersPerMin);
    pump->setContinuousFlowRate(TerraSingleMeasurement(60.0f, Terra_UnitsType_LiqFlowRate_LitersPerMin));
    pump->setSourceReservoir(source);
    pump->setDestinationReservoir(destination);
    pump->setEnableMode(Terra_EnableMode_Lowest);
    source->getWaterVolumeSensorAttachment().setMeasurement(50.0f, Terra_UnitsType_LiqVolume_Liters);
    destination->getWaterVolumeSensorAttachment().setMeasurement(10.0f, Terra_UnitsType_LiqVolume_Liters);
    assert(pump->canPump(2.0f, Terra_UnitsType_LiqVolume_Liters));
    assert(!source->isEmpty() && !source->isFilled());
    auto planned = pump->pump(2.0f, Terra_UnitsType_LiqVolume_Liters);
    assert(planned.getTimeLeft() == 2000);
    planned.unset();
    // A residual below the library's equality tolerance is a zero-dose request.
    auto noDose = pump->pump(FLT_EPSILON * 0.5f, Terra_UnitsType_LiqVolume_Liters);
    pump->update();
    assert(!noDose.isValid() && !pump->isEnabled());
    auto checkVolume = [&](float transferred) {
        float src = source->getWaterVolumeSensorAttachment().getMeasurementValue();
        float dst = destination->getWaterVolumeSensorAttachment().getMeasurementValue();
        assert(std::isfinite(src) && std::isfinite(dst));
        assert(std::fabs(src - (50.0f - transferred)) < 0.001f);
        assert(std::fabs(dst - (10.0f + transferred)) < 0.001f);
    };
    auto start = [&]() { return pump->enableActuator(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1, true); };
    auto handle = start();
    pump->update();
    assert(pump->isEnabled());
    hostAdvanceMillis(300);
    pump->update();
    handle.unset();
    pump->update();
    assert(!pump->isEnabled());
    checkVolume(0.300f);
    hostAdvanceMillis(600);
    pump->update();
    checkVolume(0.300f);

    handle = start();
    pump->update();
    hostAdvanceMillis(20);
    // A zero-intensity request wins arbitration while the original handle remains.
    auto stop = pump->enableActuator(Terra_DirectionMode_Stop, 0.0f, (millis_t)-1, true);
    pump->update();
    assert(!pump->isEnabled() && !stop.isActive());
    checkVolume(0.320f);
    hostAdvanceMillis(500);
    pump->update();
    checkVolume(0.320f);
    stop.unset();
    pump->update();
    assert(pump->isEnabled());
    hostAdvanceMillis(10);
    handle.unset();
    pump->update();
    checkVolume(0.330f);

    // Start before the 32-bit wrap, stop after it.
    hostSetMillis(UINT32_MAX - 99);
    handle = start();
    pump->update();
    hostAdvanceMillis(100); // exact zero
    pump->update();
    hostAdvanceMillis(30);
    handle.unset();
    pump->update();
    checkVolume(0.460f);

    // Start at timestamp zero and stop within the normal sampling interval.
    hostSetMillis(0);
    handle = start();
    pump->update();
    hostAdvanceMillis(20);
    handle.unset();
    pump->update();
    checkVolume(0.480f);

    // Suspension must settle actual pumped volume before stopping the output.
    controller.launch();
    handle = start();
    pump->update();
    hostAdvanceMillis(250);
    controller.suspend();
    assert(handle.isDone() && !pump->isEnabled());
    checkVolume(0.730f);
    hostAdvanceMillis(300);
    controller.launch();
    pump->update();
    assert(!pump->isEnabled());
    checkVolume(0.730f);

    pump->setContinuousFlowRate(TerraSingleMeasurement(0.0f, Terra_UnitsType_LiqFlowRate_LitersPerMin));
    handle = start();
    pump->update();
    hostAdvanceMillis(300);
    handle.unset();
    pump->update();
    hostAdvanceMillis(300);
    pump->update();
    checkVolume(0.730f);
    hostUseRealMillis();
}

// Normal runtime regression: a running load must retain its rail allocation.
static void testRailSchedulingAndRates()
{
    hostSetMillis(500);
    Terraduino controller;
    controller.init();
    auto a = controller.addValveRelay(5, false);
    auto b = controller.addValveRelay(6, false);
    auto simple = controller.addSimplePowerRail(Terra_RailType_DC12V, 1);
    auto regulated = controller.addRegulatedPowerRail(Terra_RailType_DC12V, 100.0f);
    assert(a && b && simple && regulated);
    a->setParentRail(simple);
    b->setParentRail(simple);
    a->setEnableMode(Terra_EnableMode_InOrder);
    b->setEnableMode(Terra_EnableMode_InOrder);
    auto first = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    auto second = b->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    for (int i = 0; i < 5; ++i) {
        a->update(); b->update();
        assert(a->isEnabled() && !b->isEnabled() && simple->getActiveCount() == 1);
        hostAdvanceMillis(20);
    }
    a->update(); b->update();
    assert(!a->isEnabled() && b->isEnabled() && simple->getActiveCount() == 1);
    second.unset(); b->update();
    assert(simple->getActiveCount() == 0);

    a->setContinuousPowerUsage(TerraSingleMeasurement(60.0f, Terra_UnitsType_Power_Wattage));
    b->setContinuousPowerUsage(TerraSingleMeasurement(60.0f, Terra_UnitsType_Power_Wattage));
    regulated->setPowerUnits(Terra_UnitsType_Power_Wattage);
    a->setParentRail(regulated);
    b->setParentRail(regulated);
    first = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    second = b->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    for (int i = 0; i < 5; ++i) {
        a->update(); b->update();
        assert(a->isEnabled() && !b->isEnabled());
        assert(regulated->getCapacity() > 0.5f && regulated->getCapacity() < 1.0f);
        hostAdvanceMillis(20);
    }
    a->update(); b->update();
    assert(!a->isEnabled() && b->isEnabled());
    second.unset(); b->update();

    TerraActuatorAttachment attachment(nullptr, 0);
    attachment.setObject(a);
    attachment.setRateMultiplier(0.5f);
    attachment.setupActivation(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1);
    assert(attachment.getTimeLeft() == (millis_t)-1);
    attachment.setupActivation(Terra_DirectionMode_Forward, 1.0f, 100);
    assert(attachment.getTimeLeft() == 50);
    attachment.enableActivation();
    a->update();
    assert(a->isEnabled());
    hostAdvanceMillis(50);
    a->update();
    assert(!a->isEnabled());

    attachment.setupActivation(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1);
    attachment.enableActivation(); a->update();
    assert(a->isEnabled());
    attachment.setObject(b);
    a->update();
    assert(!a->isEnabled());
    attachment.enableActivation(); b->update();
    assert(b->isEnabled());
    // A negligible residual from rate calculations is effectively zero,
    // including for an unlimited binary activation.
    attachment.setRateMultiplier(FLT_EPSILON * 0.5f);
    b->update();
    assert(!b->isEnabled() && attachment.getTimeLeft() == 0);
    attachment.setRateMultiplier(0.5f);
    attachment.enableActivation(); b->update();
    assert(b->isEnabled());
    attachment.setRateMultiplier(0.0f);
    b->update();
    assert(!b->isEnabled());

    auto running = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1);
    a->update();
    assert(a->isEnabled());
    running = TerraActivation(Terra_DirectionMode_Stop, 0.0f, 50, Terra_ActivationFlags_None);
    a->update();
    assert(!a->isEnabled());
    hostAdvanceMillis(50); a->update();
    assert(running.isDone());

    hostUseRealMillis();
}

// Suspending and editing a populated system must release its output allocations.
static void testControllerLifecycle()
{
    hostSetMillis(500);
    Terraduino controller;
    controller.init();
    controller.launch();
    auto a = controller.addValveRelay(5, false);
    auto b = controller.addValveRelay(6, false);
    auto rail = controller.addSimplePowerRail(Terra_RailType_DC12V, 1);
    assert(a && b && rail);
    a->setParentRail(rail);
    b->setParentRail(rail);
    a->setEnableMode(Terra_EnableMode_InOrder);
    b->setEnableMode(Terra_EnableMode_InOrder);

    auto active = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    auto queued = b->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    a->update();
    b->update();
    assert(a->isEnabled() && !b->isEnabled() && rail->getActiveCount() == 1);

    hostAdvanceMillis(30);
    controller.suspend();
    assert(!controller.inOperationalMode());
    assert(!a->isEnabled() && !b->isEnabled() && rail->getActiveCount() == 0);
    assert(active.isDone() && !active.isActive() && active.getTimeActive() == 30);
    assert(queued.isDone() && !queued.isActive() && queued.getTimeActive() == 0);
    hostAdvanceMillis(1000);
    controller.launch();
    a->update();
    b->update();
    assert(!a->isEnabled() && !b->isEnabled());

    // Unregister a running actuator while a second actuator is waiting for the rail.
    active = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, (millis_t)-1);
    queued = b->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 100);
    a->update();
    b->update();
    assert(a->isEnabled() && !b->isEnabled());
    hostAdvanceMillis(20);
    assert(controller.unregisterObject(a));
    assert(!controller.objectById(a->getId()));
    assert(!a->isEnabled() && !active.isActive());
    b->update();
    assert(b->isEnabled() && rail->getActiveCount() == 1);
    hostAdvanceMillis(100);
    b->update();
    assert(!b->isEnabled() && rail->getActiveCount() == 0);

    // The same configured actuator can be registered again without resuming
    // the cancelled request or retaining an old rail allocation.
    assert(controller.registerObject(a));
    a->update();
    assert(!a->isEnabled());
    auto restarted = a->TerraActuator::enableActuator(Terra_DirectionMode_Forward, 1.0f, 50);
    a->update();
    assert(a->isEnabled() && restarted.isActive());
    hostAdvanceMillis(50);
    a->update();
    assert(!a->isEnabled());
    // Replace the hardware in its original logical slot while retaining the
    // old object reference for inspection. An explicit rebind must select the
    // replacement, not just compare the two logical keys.
    TerraActuatorAttachment attachment;
    attachment.setObject(a);
    assert(controller.unregisterObject(a));
    auto replacement = controller.addValveRelay(9, false);
    assert(replacement && replacement->getKey() == a->getKey());
    replacement->setEnableMode(Terra_EnableMode_InOrder);
    attachment.setObject(replacement);
    assert(attachment.getObject().get() == replacement.get());
    attachment.setupActivation(Terra_DirectionMode_Forward, 1.0f, 50);
    attachment.enableActivation();
    replacement->update();
    assert(replacement->isEnabled() && !a->isEnabled());
    hostAdvanceMillis(50);
    replacement->update();
    assert(!replacement->isEnabled());

    controller.suspend();
    hostUseRealMillis();
}

int main()
{
    testControllerLifecycle();
    testRailSchedulingAndRates();
    testActivationAccounting();
    testPumpLifecycle();

    Terraduino controller;
    controller.init();

    auto pump = controller.addPumpRelay(5, false);
    assert(pump);
    assert(pump->getOutputPin().isValid());

    TerraCalibrationData calibration(pump->getId(), Terra_UnitsType_Raw_1);
    calibration.setFromTwoPoints(0.0f, 0.0f, 1.0f, 1.0f);
    pump->setUserCalibrationData(&calibration);
    assert(pump->getUserCalibrationData() != nullptr);
    controller.clearUserCalibrations();
    assert(pump->getUserCalibrationData() == nullptr);

    TerraActivationHandle first = pump->enableActuator(Terra_DirectionMode_Forward, 0.4f);
    TerraActivationHandle second = pump->enableActuator(Terra_DirectionMode_Forward, 0.8f);
    pump->setEnableMode(Terra_EnableMode_Highest);
    pump->update();
    assert(pump->isEnabled());
    assert(isFPEqual(pump->getDriveIntensity(), 1.0f));

    first.unset();
    second.unset();
    pump->update();
    assert(!pump->isEnabled());

    auto valve = controller.addValveRelay(7, true);
    assert(valve);
    assert(valve->getActuatorType() == Terra_ActuatorType_Valve);

    auto leak = controller.addLeakIndicator(9, true);
    assert(leak);
    digitalWrite(9, LOW);
    assert(leak->takeMeasurement(true));
    assert(leak->isActive(false));

    std::cout << "PASS Terraduino hardware" << std::endl;
    return 0;
}
