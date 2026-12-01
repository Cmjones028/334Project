
#include <msp430.h>
#include "lcd.h"


// Transmits one byte to the LCD through UART
// Includes a short delay to ensure reliable communication
static void sendByte(unsigned char data)
{
    while(!(UCA0IFG & UCTXIFG)); // Wait for TX buffer
    UCA0TXBUF = data;

    while(UCA0STATW & UCBUSY);  // Wait for UART transmission
    __delay_cycles(100);       // Allow LCD to process byte
}


void clear_screen(void)
{
    sendByte(0xFE);
    sendByte(0x58);

    __delay_cycles(10000);
}

void set_cursor_position(unsigned char row, unsigned char column)
{
    sendByte(0xFE);
    sendByte(0x47);
    sendByte(column);
    sendByte(row);
}

void draw_character(char ch, unsigned char row, unsigned char column)
{
    set_cursor_position(row, column);
    sendByte(ch);
}

void setLCDSize(void)
{
    sendByte(0xFE);
    sendByte(0x58);
    sendByte(0x14);
    sendByte(0x04);
}

void autoscroll_off(void)
{
    sendByte(0xFE);
    sendByte(0x52);
}

void erase_cell(unsigned char row, unsigned char column)
{
    draw_character(' ', row, column);
}
