#include "Terraduino.h"
#include <cassert>
#include <iostream>


static int callbackValue = 0;
static void callbackFunction(int value) { callbackValue = value; }

static void testSlotComparison()
{
    struct First {
        int value = 0;
        void receive(int input) { value += input; }
        void other(int input) { value -= input; }
        void update(TerraActuatorAttachment *) { ++value; }
    } first, otherFirst;
    struct Second {
        int value = 0;
        void receive(int input) { value += input; }
        void update(TerraActuatorAttachment *) { ++value; }
    } second;
    MethodSlot<First, int> a(&first, &First::receive), same(&first, &First::receive);
    MethodSlot<First, int> differentObject(&otherFirst, &First::receive), differentMethod(&first, &First::other);
    MethodSlot<Second, int> b(&second, &Second::receive);
    FunctionSlot<int> fn(&callbackFunction);
    assert(a == &same && !(a == &differentObject) && !(a == &differentMethod));
    assert(!(a == &b) && !(b == &a) && !(a == &fn) && !(fn == &a) && !(a == nullptr));
    auto clone = a.clone();
    assert(a == clone);
    delete clone;
    Signal<int> signal;
    signal.attach(a);
    signal.attach(b);
    signal.attach(fn);
    signal.detach(b);
    signal.fire(3);
    assert(first.value == 3 && second.value == 0 && callbackValue == 3);
    signal.detach(same);
    signal.fire(4);
    assert(first.value == 3 && callbackValue == 4);
    signal.detach(fn);
    signal.fire(5);
    assert(callbackValue == 4);
    TerraActuatorAttachment attachment;
    attachment.setUpdateMethod(&First::update, &first);
    (*attachment.getUpdateSlot())(&attachment);
    attachment.setUpdateMethod(&Second::update, &second);
    (*attachment.getUpdateSlot())(&attachment);
    assert(first.value == 4 && second.value == 1);
}

int main()
{
    testSlotComparison();
    Terraduino controller;
    controller.init();

    SharedPtr<TerraObject> nullObject;
    assert(!controller.registerObject(nullObject));
    assert(!controller.unregisterObject(nullObject));

    auto first = controller.addWaterReservoir(1000.0f);
    auto second = controller.addWaterReservoir(1000.0f);
    assert(first && second);
    assert(first->getId().isReservoirType());
    assert(first->getId().objTypeAs.reservoirType == Terra_ReservoirType_Water);
    assert(first->getId().posIndex != second->getId().posIndex);
    assert(first->getKey() != second->getKey());

    TerraSingleMeasurement celsius(20.0f, Terra_UnitsType_Temperature_Celsius, 100, 1);
    TerraSingleMeasurement fahrenheit = celsius.asUnits(Terra_UnitsType_Temperature_Fahrenheit);
    assert(fahrenheit.isSet());
    assert(isFPEqual(fahrenheit.value, 68.0f));

    auto level = controller.addRemoteSensor(Terra_SensorType_Level, Terra_UnitsType_LiqVolume_Liters);
    assert(level);
    level->receiveReport(500.0f, Terra_UnitsType_LiqVolume_Liters, 200, true);
    const TerraMeasurement *measurement = level->getMeasurement(false);
    assert(measurement && measurement->isSingleType());
    assert(getMeasurementUnits(measurement) == Terra_UnitsType_LiqVolume_Liters);

    TerraCalibrationData calibration(level->getId(), Terra_UnitsType_LiqVolume_Liters);
    calibration.setFromTwoPoints(0.0f, 0.0f, 1.0f, 1000.0f);
    level->setUserCalibrationData(&calibration);
    assert(controller.hasUserCalibrations());
    assert(level->getUserCalibrationData() != nullptr);
    controller.clearUserCalibrations();
    assert(!controller.hasUserCalibrations());
    assert(level->getUserCalibrationData() == nullptr);
    assert(controller.getUserCalibrationData(level->getKey()) == nullptr);
    TerraData *saved = first->newSaveData();
    assert(saved && saved->isObjectData());
    TerraObject *restored = newObjectFromData(static_cast<TerraObjectData *>(saved));
    assert(restored);
    assert(restored->getId() == first->getId());
    delete restored;
    delete saved;

    std::cout << "PASS Terraduino infrastructure" << std::endl;
    return 0;
}
