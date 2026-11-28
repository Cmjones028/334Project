
#include <msp430.h>
#include "lcd.h"


//lcd was showing random ch so iadded this to try and slow things down
// one byte at a time and added delay
static void sendByte(unsigned char data)
{
    while(!(UCA0IFG & UCTXIFG)); // wait for the tx to be ready
    UCA0TXBUF = data;

    while(UCA0STATW & UCBUSY);  // checking if its still bust 
    __delay_cycles(10000);       // Allow LCD to process byte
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
