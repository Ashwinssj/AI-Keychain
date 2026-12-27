// Only so that the libraries compile; the display is on I2C.
#pragma once
#define SPI_LSBFIRST 0
#define SPI_MSBFIRST 1
#define SPI_MODE0 0
#define SPI_MODE1 1
#define SPI_MODE2 2
#define SPI_MODE3 3
class SPIClass {};
class SPISettings {};
extern SPIClass SPI;
