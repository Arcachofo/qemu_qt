/***************************************************************************
 *   Copyright (C) 2025 by Santiago González                               *
 *                                                                         *
 ***( see copyright.txt file at root folder )*******************************/

#ifndef QEMU_SIMULIFACE_H
#define QEMU_SIMULIFACE_H

#include <stdint.h>
#include <stdbool.h>

#include "qemu/typedefs.h"

// ------------------------------------------------
// -------- ARENA ---------------------------------

typedef struct qemuArena{
    uint64_t simuTime;    // in ps
    uint64_t qemuTime;    // in ps
    uint64_t regData;
    uint64_t regAddr;
    uint64_t irqNumber;
    uint64_t irqLevel;
    uint64_t simuAction;
    uint64_t qemuAction;
    uint64_t running;
    int64_t  loop_timeout_ns;
    double   ps_per_inst;
    uint64_t i2cRxData[2];   // Last byte received by a SimulIDE TWI bridge
    uint64_t i2cRxReady[2]; // Set after i2cRxData is published
    uint64_t gpioIn;         // GPIO input levels published by SimulIDE
    uint64_t gpioSeq;        // Incremented after each gpioIn update
    //uint8_t  uartRxData[2][128]; // SimulIDE-to-QEMU ESP8266 UART RX ring buffers
    //uint32_t uartRxHead[2];      // not used by now
    //uint32_t uartRxTail[2];
} qemuArena_t;

enum esp32Actions{
    ESP_GPIO_OUT = 1,
    ESP_GPIO_DIR,
    ESP_GPIO_IN,
    ESP_IOMUX,
    ESP_MATRIX_IN,
    ESP_MATRIX_OUT
};

enum arm32Actions{
    ARM_GPIO_OUT = 1,
    ARM_GPIO_CRx,
    ARM_GPIO_IN,
    ARM_ALT_OUT,
    ARM_REMAP
};

enum simAction{
    SIM_NONE=0,
    SIM_READ,
    SIM_WRITE,
    SIM_FREQ,
    SIM_INTERRUPT,
    SIM_I2C=10,
    SIM_SPI,
    SIM_USART,
    SIM_TIMER,
    SIM_GPIO_IN,
    SIM_EVENT=1<<7,
};

extern volatile qemuArena_t* m_arena;
// ------------------------------------------------


// Non-zero while a handshake spin is in progress.
// Virtual time must not advance (icount warp) while this is set.
int simuSpinActive( void );


uint64_t getQemu_ns(void);

uint64_t readReg( uint64_t addr );
void writeReg( uint64_t addr, uint64_t value );

int simuMain( int argc, char** argv );

void updtCpuFreqHz( uint32_t clockHz );
void updtSimuFreq( uint32_t cpuHz, uint32_t apbHz ); // Also notifies SimulIDE (SIM_FREQ)

void updtStmFreqs( uint32_t cpuHz, uint32_t apb1Hz, uint32_t apb2Hz );

// APB clock shared by the peripherals of the chip (one SoC per QEMU process).
// Observers are called after the value changes, with the new frequency.
typedef void (*SimuApbFreqObserver)( void *opaque, uint32_t apbHz );
uint32_t simuGetApbFreq( void );
void simuSetApbFreq( uint32_t apbHz );       // No-op if unchanged
void simuApbFreqRegister( SimuApbFreqObserver cb, void *opaque );
void simuApbFreqUnregister( SimuApbFreqObserver cb, void *opaque );

typedef void (*SimulideInterruptHandler)(uint64_t,uint64_t);
void setSimulideInterruptHandler( SimulideInterruptHandler handler );
bool dispatchSimulideInterrupt( void );

typedef void (*SimulideGpioHandler)(uint32_t state);
void setSimulideGpioHandler( SimulideGpioHandler handler );
void dispatchSimulideGpio( void );

void updtInterrupts();
void setInterrupt( uint64_t number, uint64_t level );

#endif
