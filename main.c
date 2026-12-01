#include "lcd.h"
#include <msp430.h>
#include <stdbool.h>
#include <stdlib.h>

#define NUM_ROWS 4
#define NUM_COLS 20
#define MAX_HEAT 6
#define HEAT_PER_SHOT 2
#define COOL_RATE 2
#define JAM_TICKS 5
#define MAX_COLLISIONS 3
#define ENEMY_MOVE_TICKS 6

// ------------------
//  Type Definitions
// ------------------
typedef struct {
  char cells[NUM_ROWS][NUM_COLS];
} LcdScreen;

typedef enum { NEUTRAL_X, LEFT, RIGHT } Joystick_X;

typedef enum { NEUTRAL_Y, UP, DOWN } Joystick_Y;

typedef enum { START, INIT, READY, OVERHEAT, JAM, GAMEOVER } States;

typedef struct {
  Joystick_X x;
  Joystick_Y y;
} Joystick;

typedef struct {
  int x;
  int y;
} Cell;

// ------------------
volatile bool tickFlag = false; // timer
volatile bool fireRequest = false;
volatile bool gameOver = false;
Cell hero;
bool enemies[NUM_ROWS][NUM_COLS];
bool bullets[NUM_ROWS][NUM_COLS];
int enemyTimer;
Joystick joystick;
int collisions;
int heat;
LcdScreen screen;
LcdScreen previousScreen;
int jamTicks;
volatile unsigned int xADC = 0;
volatile unsigned int yADC = 0;

// ------------------
//  LCD Screen Functions
// ------------------

// Initializes the screen with blank spaces
LcdScreen initScreen() {
  LcdScreen screen;
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      screen.cells[r][c] = ' ';
    }
  }
  return screen;
}

// Display  the screen contents
void printScreen(LcdScreen screen) {
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {

      // Only update cells that have changed
      if (screen.cells[r][c] != previousScreen.cells[r][c]) {

        draw_character(screen.cells[r][c], r + 1, c + 1);

        // Store the updated character
        previousScreen.cells[r][c] = screen.cells[r][c];
      }
    }
  }
}

// ------------------
// Joystick Functions
// ------------------

unsigned int readADC(unsigned int channel) {
  ADCCTL0 &= ~ADCENC; // Disable conversion to change channel
  ADCMCTL0 = channel; // Select ADC input channel

  ADCCTL0 |= ADCENC; // Enable conversion
  ADCCTL0 |= ADCSC;  // Start conversion

  while (ADCCTL1 & ADCBUSY)
    ; // Wait for conversion to finish

  return ADCMEM0; // Return ADC result
}
// Reads the joystick position using ADC conversions
// Determines movement based on the dominant axis
// Allows only one direction of movement per tick
Joystick pollJoystick() {
  Joystick joystick;
  int xDiff;
  int yDiff;

  xADC = readADC(ADCINCH_3);
  yADC = readADC(ADCINCH_2);

  joystick.x = NEUTRAL_X;
  joystick.y = NEUTRAL_Y;

  // Calculate distance from neutral position
  xDiff = abs((int)xADC - 3077);
  yDiff = abs((int)yADC - 3105);

  // Determine which axis has moved farther
  if (xDiff > yDiff) {
    if (xADC > 3400)
      joystick.x = LEFT;
    else if (xADC < 2600)
      joystick.x = RIGHT;
  } else {
    if (yADC > 3300)
      joystick.y = UP;
    else if (yADC < 2700)
      joystick.y = DOWN;
  }

  return joystick;
}

// ------------------
// Game Logic Functions
// ------------------

void moveEnemies(bool enemies[NUM_ROWS][NUM_COLS]) {

  bool tempEnemies[NUM_ROWS][NUM_COLS] = {false};

  // Move each enemy one space to the left
  for (int r = 0; r < NUM_ROWS; r++) {

    for (int c = 1; c < NUM_COLS; c++) {

      if (enemies[r][c]) {

        tempEnemies[r][c - 1] = true;
      }
    }
  }

  // Copy the temporary grid back into enemies
  for (int r = 0; r < NUM_ROWS; r++) {

    for (int c = 0; c < NUM_COLS; c++) {

      enemies[r][c] = tempEnemies[r][c];
    }
  }
}

void moveBullets(bool bullets[NUM_ROWS][NUM_COLS],
                 bool enemies[NUM_ROWS][NUM_COLS]) {
  bool tempBullets[NUM_ROWS][NUM_COLS] = {false};

  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      if (!bullets[r][c])
        continue;

      int next = c + 1;
      if (next >= NUM_COLS)
        continue;

      if (enemies[r][next])
        enemies[r][next] = false;
      else
        tempBullets[r][next] = true;
    }
  }

  for (int r = 0; r < NUM_ROWS; r++)
    for (int c = 0; c < NUM_COLS; c++)
      bullets[r][c] = tempBullets[r][c];
}

void checkHits(bool bullets[NUM_ROWS][NUM_COLS],
               bool enemies[NUM_ROWS][NUM_COLS]) {
  for (int r = 0; r < NUM_ROWS; r++)
    for (int c = 0; c < NUM_COLS; c++) {
      if (bullets[r][c] && enemies[r][c]) {
        bullets[r][c] = false;
        enemies[r][c] = false;
      }
    }
}

void checkCollision(bool enemies[NUM_ROWS][NUM_COLS], Cell hero) {
  if (enemies[hero.y][hero.x]) {
    enemies[hero.y][hero.x] = false;
    jamTicks = JAM_TICKS;
    collisions++;
  }
}

void checkGameOver(bool enemies[NUM_ROWS][NUM_COLS], Cell hero) {
  if (collisions >= MAX_COLLISIONS)
    gameOver = true;
  for (int r = 0; r < NUM_ROWS; r++) {
    if (enemies[r][0])
      gameOver = true;
  }
}

void tickFunction() {
  static States state = START;

  // State Transitions
  switch (state) {
  case START:
    state = INIT;
    break;
  case INIT:
    state = READY;
    break;
  case READY:
    if (gameOver) {
      state = GAMEOVER;
    } else if (jamTicks > 0) {
      state = JAM;
    } else if (heat >= MAX_HEAT) {
      state = OVERHEAT;
    } else {
      state = READY;
    }
    break;
  case OVERHEAT:
    if (gameOver) {
      state = GAMEOVER;
    } else if (jamTicks > 0) {
      state = JAM;
    } else if (heat <= 0) {
      state = READY;
    } else {
      state = OVERHEAT;
    }
    break;
  case JAM:
    if (gameOver) {
      state = GAMEOVER;
    } else if (jamTicks == 0) {
      state = READY;
    } else {
      state = JAM;
    }
    break;
  case GAMEOVER:
    if (fireRequest) {
      state = INIT;
    } else {
      state = GAMEOVER;
    }
    break;
  }

  // State Actions
  switch (state) {
  case INIT:
    // Keep track of the hero 'O' character
    hero.x = 0;
    hero.y = 0;

    // enemy grid
    for (int r = 0; r < NUM_ROWS; r++) {
      for (int c = 0; c < NUM_COLS; c++) {
        enemies[r][c] = false;
        bullets[r][c] = false;
      }
    }

    enemyTimer = 0;
    jamTicks = 0;
    gameOver = false;
    collisions = 0;
    heat = 0;
    fireRequest = false;

    screen = initScreen();
    screen.cells[hero.y][hero.x] = 'O';

    break;
  case READY:
    checkGameOver(enemies, hero);
    if (joystick.x == LEFT && hero.x > 0) {
      hero.x--;
    }
    if (joystick.x == RIGHT && hero.x < NUM_COLS - 1) {
      hero.x++;
    }
    if (joystick.y == UP && hero.y > 0) {
      hero.y--;
    }
    if (joystick.y == DOWN && hero.y < NUM_ROWS - 1) {
      hero.y++;
    }

    if (fireRequest) {
      fireRequest = false;
      bullets[hero.y][hero.x] = true;
      heat = heat + HEAT_PER_SHOT;
    }
    moveBullets(bullets, enemies);

    enemyTimer++;
    if (enemyTimer >= ENEMY_MOVE_TICKS) {
      enemyTimer = 0;
      moveEnemies(enemies);
      for (int r = 0; r < NUM_ROWS; r++) {
        if (rand() % 2 == 0) {
          enemies[r][NUM_COLS - 1] = true;
        }
      }
    }

    checkHits(bullets, enemies);

    checkCollision(enemies, hero);
    checkGameOver(enemies, hero);

    // clear screen
    screen = initScreen();

    // places the enemies on the real board
    for (int r = 0; r < NUM_ROWS; r++) {
      for (int c = 0; c < NUM_COLS; c++) {
        if (enemies[r][c])
          screen.cells[r][c] = 'X';
        if (bullets[r][c])
          screen.cells[r][c] = '-';
      }
    }

    heat -= (COOL_RATE / 2);
    if (heat < 0)
      heat = 0;

    screen.cells[hero.y][hero.x] = 'O';
    break;
  case OVERHEAT:
    if (joystick.x == LEFT && hero.x > 0) {
      hero.x--;
    }
    if (joystick.x == RIGHT && hero.x < NUM_COLS - 1) {
      hero.x++;
    }
    if (joystick.y == UP && hero.y > 0) {
      hero.y--;
    }
    if (joystick.y == DOWN && hero.y < NUM_ROWS - 1) {
      hero.y++;
    }

    moveBullets(bullets, enemies);

    enemyTimer++;
    if (enemyTimer >= ENEMY_MOVE_TICKS) {
      enemyTimer = 0;
      moveEnemies(enemies);
      for (int r = 0; r < NUM_ROWS; r++) {
        if (rand() % 2 == 0) {
          enemies[r][NUM_COLS - 1] = true;
        }
      }
    }

    checkHits(bullets, enemies);
    checkCollision(enemies, hero);
    checkGameOver(enemies, hero);

    // clear screen
    screen = initScreen();

    // places the enemies on the real board
    for (int r = 0; r < NUM_ROWS; r++) {
      for (int c = 0; c < NUM_COLS; c++) {
        if (enemies[r][c])
          screen.cells[r][c] = 'X';
        if (bullets[r][c])
          screen.cells[r][c] = '-';
      }
    }

    screen.cells[hero.y][hero.x] = 'O';
    fireRequest = false;

    heat -= COOL_RATE;
    if (heat < 0)
      heat = 0;

    break;

  case JAM:
    if (joystick.x == LEFT && hero.x > 0) {
      hero.x--;
    }
    if (joystick.x == RIGHT && hero.x < NUM_COLS - 1) {
      hero.x++;
    }
    if (joystick.y == UP && hero.y > 0) {
      hero.y--;
    }
    if (joystick.y == DOWN && hero.y < NUM_ROWS - 1) {
      hero.y++;
    }

    moveBullets(bullets, enemies);

    enemyTimer++;
    if (enemyTimer >= ENEMY_MOVE_TICKS) {
      enemyTimer = 0;
      moveEnemies(enemies);
      for (int r = 0; r < NUM_ROWS; r++) {
        if (rand() % 2 == 0) {
          enemies[r][NUM_COLS - 1] = true;
        }
      }
    }

    checkHits(bullets, enemies);
    checkCollision(enemies, hero);
    checkGameOver(enemies, hero);

    // clear screen
    screen = initScreen();

    // places the enemies on the real board
    for (int r = 0; r < NUM_ROWS; r++) {
      for (int c = 0; c < NUM_COLS; c++) {
        if (enemies[r][c])
          screen.cells[r][c] = 'X';
        if (bullets[r][c])
          screen.cells[r][c] = '-';
      }
    }

    fireRequest = false;
    screen.cells[hero.y][hero.x] = 'O';
    jamTicks--;
    break;
  case GAMEOVER: {
    screen = initScreen(); // Clear the screen array

    char oMessage[] = "GAME OVER";
    int i = 0;
    for (int c = (NUM_COLS / 2) - 4; c <= (NUM_COLS / 2) + 4; c++) {
      screen.cells[1][c] = oMessage[i];
      i++;
    }
    break;
  }
  }
}

// ------------------
// Hardware Initialization
// ------------------

void onBoot(void) {
  WDTCTL = WDTPW | WDTHOLD; // Stop watchdog timer

  // Configure P1.7 for UART TX
  P1SEL0 |= BIT7;
  P1SEL1 &= ~BIT7;

  // Configure UART A0
  UCA0CTLW0 |= UCSWRST;
  UCA0CTLW0 |= UCSSEL__SMCLK;

  UCA0BRW = 104;
  UCA0MCTLW = 0xD600;

  UCA0CTLW0 &= ~UCSWRST;

  // Configure P1.2 and P1.3 for analog input
  P1SEL0 |= BIT2 | BIT3;
  P1SEL1 |= BIT2 | BIT3;

  // Configure ADC
  ADCCTL0 = ADCSHT_2 | ADCON;
  ADCCTL1 = ADCSHP;
  ADCCTL2 = ADCRES_2;

  // Configure SW2 (P3.5) as fire button
  P3DIR &= ~BIT5; // Set as input
  P3IES &= ~BIT5; // Rising-edge interrupt
  P3IFG &= ~BIT5; // Clear interrupt flag
  P3IE |= BIT5;   // Enable interrupt

  PM5CTL0 &= ~LOCKLPM5;

  // Initialize LCD
  __delay_cycles(100000);
  setLCDSize();
  autoscroll_off();

  __delay_cycles(500000);
  clear_screen();
  __delay_cycles(100000);

  // Configure Timer B0 for 250ms
  TB0CCR0 = 31249;
  TB0CCTL0 = CCIE;
  TB0CTL = TBSSEL__SMCLK | ID__8 | MC__UP | TBCLR;

  // Enable global interrupts
  __enable_interrupt();
}
int main(void) {
  //----------------------
  // Initialization
  //----------------------
  onBoot();

  screen = initScreen();
  previousScreen = initScreen();

  //----------------------

  while (1) {
    if (tickFlag) {
      tickFlag = false;

      joystick = pollJoystick();
      tickFunction();
      printScreen(screen);
    }
  }
}

// ------------------
// Interrupt Service Routines
// ------------------

#pragma vector = TIMER0_B0_VECTOR
__interrupt void Timer_B0_ISR(void) { tickFlag = true; }
#pragma vector = PORT3_VECTOR
__interrupt void Port_3_ISR(void) {
  if (P3IFG & BIT5) {
    fireRequest = true;
    P3IFG &= ~BIT5;
  }
}
