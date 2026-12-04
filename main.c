#include "lcd.h"
#include <msp430.h>
#include <stdbool.h>
#include <stdlib.h>

#define NUM_ROWS 4
#define NUM_COLS 20

#define MAX_HEAT 12     // heat level that triggers OVERHEAT
#define HEAT_PER_SHOT 4 // heat added per shot
#define READY_COOL 2    // heat removed per tick while READY / JAM
#define OVERHEAT_COOL 1 // heat removed per tick while OVERHEAT (~3 s lockout)
#define JAM_TICKS 5     // ticks the gun stays jammed after the hero is hit

#define MAX_LIVES 3
#define INVULN_TICKS 12 // 12 ticks * 250 ms = 3 s of invulnerability

#define BANNER_TICKS 8        // ticks the "STAGE n" banner is shown (2 s)
#define START_SPAWN_CHANCE 45 // % chance per row to spawn, stage 1
#define SPAWN_CHANCE_STEP 2   // extra % per stage
#define MAX_SPAWN_CHANCE 80
#define START_MOVE_PERIOD 6   // ticks between enemy steps, stage 1
#define MIN_MOVE_PERIOD 3     // fastest enemy speed
#define STAGES_PER_SPEEDUP 4  // enemies move 1 tick faster every N stages
#define LINE_COL 13           // column of the starting enemy line

#define EMPTY 0
#define ENEMY_X 1
#define ENEMY_Y_FULL 4       // 'Y' with 3 HP
#define Y_STAGES_PER_ENEMY 5 // one Y per 5 stages: 5-9 -> 1, 10-14 -> 2 ...

#define KILL_POINTS 10
#define Y_KILL_POINTS 50
#define STAGE_BONUS 1000

// ==================================================
//  Type Definitions
// ==================================================
typedef struct {
  char cells[NUM_ROWS][NUM_COLS];
} LcdScreen;

typedef enum { NEUTRAL_X, LEFT, RIGHT } Joystick_X;
typedef enum { NEUTRAL_Y, UP, DOWN } Joystick_Y;

typedef struct {
  Joystick_X x;
  Joystick_Y y;
} Joystick;

typedef struct {
  int x;
  int y;
} Cell;

typedef enum { GAME_START, GAME_PLAY, GAME_OVER } GameState;
typedef enum { P_INIT, P_ALIVE, P_ROOTED, P_HIT, P_INVULN, P_GOAL, P_DEAD } PlayerState;
typedef enum { GUN_INIT, GUN_READY, GUN_OVERHEAT, GUN_JAM } GunState;
typedef enum { E_INIT, E_STAGE, E_RUN, E_BREACH } EnemyState;

static GameState gameState = GAME_START;
static PlayerState playerState = P_INIT;
static GunState gunState = GUN_INIT;
static EnemyState enemyState = E_INIT;

static bool resetRequest = false;   // Game -> all
static bool heroCollided = false;   // collision check -> Player
static bool playerHitFlag = false;  // Player -> Gun
static bool playerDeadFlag = false; // Player -> Game
static bool breachFlag = false;     // Enemy -> Game
static bool stageUpFlag = false;    // Player -> Enemy
static bool shotFiredFlag = false;  // Gun -> Player

volatile bool tickFlag = false;    // set by Timer B0 every 250 ms
volatile bool fireRequest = false; // set by SW2 (P3.5)
volatile unsigned int xADC = 0;
volatile unsigned int yADC = 0;

unsigned char enemies[NUM_ROWS][NUM_COLS]; // see 'Enemy types' above
bool bullets[NUM_ROWS][NUM_COLS];
Joystick joystick;
LcdScreen screen;
LcdScreen previousScreen;

// Player
Cell hero;
int lives;
int invulnTicks;

// Gun
int heat;
int jamTicks;

// Enemy / stage
int stage;
int spawnChance; // % chance per row to spawn on each enemy step
int movePeriod;  // ticks between enemy steps this stage
int enemyTimer;  // counts up to movePeriod
int bannerTicks; // ticks left on the "STAGE n" banner

// Score
unsigned long score;
bool newHighScore;

// High score lives in FRAM so it survives power cycles.
// PERSISTENT = initialized once when the program is flashed, never by startup.
#pragma PERSISTENT(highScore)
unsigned long highScore = 0;

// ============================================================================
//  LCD Screen Functions
// ============================================================================

// Fills the screen buffer with blank spaces
void clearScreen(LcdScreen *s) {
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      s->cells[r][c] = ' ';
    }
  }
}

// Writes a string into the buffer. Returns the column after the last char.
int drawText(LcdScreen *s, int row, int col, const char *text) {
  while (*text && col < NUM_COLS) {
    s->cells[row][col++] = *text++;
  }
  return col;
}

// Writes an unsigned number into the buffer (avoids pulling in sprintf).
// Returns the column after the last digit.
int drawNumber(LcdScreen *s, int row, int col, unsigned long n) {
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do {
    buf[--i] = (char)('0' + (n % 10));
    n /= 10;
  } while (n > 0 && i > 0);
  return drawText(s, row, col, &buf[i]);
}

// Sends only the cells that changed since the last frame over UART
// (passed by pointer so the 80-byte buffer is not copied every tick)
void printScreen(const LcdScreen *s) {
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      if (s->cells[r][c] != previousScreen.cells[r][c]) {
        draw_character(s->cells[r][c], r + 1, c + 1);
        previousScreen.cells[r][c] = s->cells[r][c];
      }
    }
  }
}

// ============================================================================
//  Joystick Functions
// ============================================================================
unsigned int readADC(unsigned int channel) {
  ADCCTL0 &= ~ADCENC; // Disable conversion to change channel
  ADCMCTL0 = channel; // Select ADC input channel

  ADCCTL0 |= ADCENC; // Enable conversion
  ADCCTL0 |= ADCSC;  // Start conversion

  while (ADCCTL1 & ADCBUSY)
    ; // Wait for conversion to finish

  return ADCMEM0;
}

// Reads the joystick and returns one direction, based on the dominant axis
Joystick pollJoystick(void) {
  Joystick js;
  int xDiff;
  int yDiff;

  xADC = readADC(ADCINCH_3);
  yADC = readADC(ADCINCH_2);

  js.x = NEUTRAL_X;
  js.y = NEUTRAL_Y;

  // Distance from the measured neutral position
  xDiff = abs((int)xADC - 3077);
  yDiff = abs((int)yADC - 3105);

  if (xDiff > yDiff) {
    if (xADC > 3400)
      js.x = LEFT;
    else if (xADC < 2600)
      js.x = RIGHT;
  } else {
    if (yADC > 3300)
      js.y = UP;
    else if (yADC < 2700)
      js.y = DOWN;
  }

  return js;
}

// ============================================================================
//  Shared Game Logic Helpers
// ============================================================================

// Moves the hero one cell based on the joystick, staying on the board.
// If canReachGoal is false the hero is stopped one column short of the goal.
void moveHero(bool canReachGoal) {
  int maxX = canReachGoal ? NUM_COLS - 1 : NUM_COLS - 2;
  if (joystick.x == LEFT && hero.x > 0)
    hero.x--;
  if (joystick.x == RIGHT && hero.x < maxX)
    hero.x++;
  if (joystick.y == UP && hero.y > 0)
    hero.y--;
  if (joystick.y == DOWN && hero.y < NUM_ROWS - 1)
    hero.y++;
}

// Shifts every enemy one column left (enemies in column 0 fall off)
void moveEnemies(void) {
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS - 1; c++) {
      enemies[r][c] = enemies[r][c + 1];
    }
    enemies[r][NUM_COLS - 1] = EMPTY;
  }
}

// Applies one bullet hit to the enemy at (r, c).
// 'X' dies in one hit; 'Y' loses one HP and dies on its third hit.
void damageEnemy(int r, int c) {
  unsigned char e = enemies[r][c];
  if (e == ENEMY_X) {
    enemies[r][c] = EMPTY;
    score += KILL_POINTS;
  } else if (e == ENEMY_X + 1) { // 'Y' on its last HP
    enemies[r][c] = EMPTY;
    score += Y_KILL_POINTS;
  } else if (e > ENEMY_X + 1) {
    enemies[r][c] = e - 1;
  }
}

// Moves every bullet one column right. A bullet that would move into an
// enemy destroys it (prevents bullets and enemies passing through each other)
void moveBullets(void) {
  for (int r = 0; r < NUM_ROWS; r++) {
    // Walk right-to-left so a bullet is never moved twice in one tick
    for (int c = NUM_COLS - 1; c >= 0; c--) {
      if (!bullets[r][c])
        continue;

      bullets[r][c] = false;
      int next = c + 1;
      if (next >= NUM_COLS)
        continue; // bullet leaves the screen

      if (enemies[r][next]) {
        damageEnemy(r, next); // bullet is used up either way
      } else {
        bullets[r][next] = true;
      }
    }
  }
}

// True if any enemy has reached column 0
bool enemyAtLeftEdge(void) {
  for (int r = 0; r < NUM_ROWS; r++) {
    if (enemies[r][0])
      return true;
  }
  return false;
}

// Sets the difficulty for the current stage and clears the board
// so the player gets a fresh start
void startStage(void) {
  spawnChance = START_SPAWN_CHANCE + SPAWN_CHANCE_STEP * (stage - 1);
  if (spawnChance > MAX_SPAWN_CHANCE)
    spawnChance = MAX_SPAWN_CHANCE;

  movePeriod = START_MOVE_PERIOD - (stage - 1) / STAGES_PER_SPEEDUP;
  if (movePeriod < MIN_MOVE_PERIOD)
    movePeriod = MIN_MOVE_PERIOD;

  for (int r = 0; r < NUM_ROWS; r++)
    for (int c = 0; c < NUM_COLS; c++)
      enemies[r][c] = EMPTY;

  bannerTicks = BANNER_TICKS;
  enemyTimer = 0;
}

// Places a full column of enemies (all rows) at the start of a stage
void spawnStartingLine(void) {
  for (int r = 0; r < NUM_ROWS; r++) {
    enemies[r][LINE_COL] = ENEMY_X;
  }
}

// From stage 5 on, places armored 'Y' enemies behind the starting line:
// stages 1-4 -> 0, 5-9 -> 1, 10-14 -> 2, ... with no upper limit.
// They fill the right-most column first (4 per column), then the next
// column to the left, stopping before the starting line.
void spawnArmoredEnemies(void) {
  int count = stage / Y_STAGES_PER_ENEMY;
  int row = rand() % NUM_ROWS; // random start row, then consecutive rows

  for (int i = 0; i < count; i++) {
    int col = (NUM_COLS - 1) - (i / NUM_ROWS);
    if (col <= LINE_COL)
      break; // no room left behind the line
    enemies[(row + i) % NUM_ROWS][col] = ENEMY_Y_FULL;
  }
}

// Advances the enemies when their timer expires, then spawns new ones
// in the right-most column (endless)
void stepEnemies(void) {
  enemyTimer++;
  if (enemyTimer < movePeriod)
    return;

  enemyTimer = 0;
  moveEnemies();

  for (int r = 0; r < NUM_ROWS; r++) {
    if (rand() % 100 < spawnChance)
      enemies[r][NUM_COLS - 1] = ENEMY_X;
  }
}

// Saves the score to FRAM if it beats the high score
void updateHighScore(void) {
  newHighScore = false;
  if (score > highScore) {
    SYSCFG0 = FRWPPW | DFWP;        // unlock program FRAM
    highScore = score;
    SYSCFG0 = FRWPPW | PFWP | DFWP; // lock it again
    newHighScore = true;
  }
}

// Bullet-vs-enemy and hero-vs-enemy checks.
// Called after the player moves AND after the enemies move, so a collision
// can't be missed when the hero and an enemy swap cells in the same tick.
void resolveCollisions(void) {
  if (gameState != GAME_PLAY)
    return;

  // Bullet and enemy in the same cell
  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      if (bullets[r][c] && enemies[r][c]) {
        bullets[r][c] = false;
        damageEnemy(r, c);
      }
    }
  }

  // Enemy on the hero's cell: the enemy is always destroyed, but only
  // counts as a hit if the hero is not invulnerable
  if (enemies[hero.y][hero.x]) {
    enemies[hero.y][hero.x] = EMPTY;
    if (playerState == P_ALIVE || playerState == P_ROOTED)
      heroCollided = true;
  }
}

// ============================================================================
//  GAME State Machine
//  START -> PLAY ; PLAY -> OVER (player dead or breach) ; OVER -> PLAY (fire)
// ============================================================================
void tickGame(void) {
  // Transitions
  switch (gameState) {
  case GAME_START:
    resetRequest = true;
    gameState = GAME_PLAY;
    break;

  case GAME_PLAY:
    if (playerDeadFlag || breachFlag) {
      fireRequest = false; // ignore a press made just before dying
      updateHighScore();
      gameState = GAME_OVER;
    }
    break;

  case GAME_OVER:
    if (fireRequest) {
      fireRequest = false;
      resetRequest = true;
      gameState = GAME_PLAY;
    }
    break;
  }

  // Actions
  switch (gameState) {
  case GAME_PLAY:
    if (resetRequest) {
      playerDeadFlag = false;
      breachFlag = false;
      playerHitFlag = false;
      stageUpFlag = false;
      shotFiredFlag = false;
      score = 0;
      // Seed the RNG with joystick noise + timer so every game is different
      srand(xADC ^ (yADC << 3) ^ TB0R);
    }
    break;

  default:
    break;
  }
}

// ============================================================================
//  PLAYER State Machine
//  INIT -> ALIVE
//  ALIVE  -> HIT (collision) | GOAL (reached right edge) | ROOTED (just fired)
//  ROOTED -> HIT (collision) | ROOTED (fired again) | ALIVE
//  HIT -> DEAD (no lives) | INVULN ; INVULN -> ALIVE (timer done)
//  GOAL -> ALIVE
//  (INVULN can't reach the goal: the hero stops one column short)
// ============================================================================
void tickPlayer(void) {
  if (gameState != GAME_PLAY)
    return; // frozen while GAME OVER is displayed

  // Transitions
  if (resetRequest) {
    playerState = P_INIT;
  } else {
    switch (playerState) {
    case P_INIT:
      playerState = P_ALIVE;
      break;

    case P_ALIVE:
      if (heroCollided) {
        playerState = P_HIT;
      } else if (hero.x == NUM_COLS - 1) {
        playerState = P_GOAL;
      } else if (shotFiredFlag) {
        shotFiredFlag = false;
        playerState = P_ROOTED;
      }
      break;

    case P_ROOTED:
      if (heroCollided) {
        playerState = P_HIT;
      } else if (shotFiredFlag) {
        shotFiredFlag = false; // fired again: stay rooted
      } else {
        playerState = P_ALIVE;
      }
      break;

    case P_HIT:
      if (lives <= 0)
        playerState = P_DEAD;
      else
        playerState = P_INVULN;
      break;

    case P_INVULN:
      if (invulnTicks <= 0)
        playerState = P_ALIVE;
      break;

    case P_GOAL:
      playerState = P_ALIVE;
      break;

    case P_DEAD:
      break; // waits for the Game SM to reset it
    }
  }

  // Actions
  switch (playerState) {
  case P_INIT:
    hero.x = 0;
    hero.y = 0;
    lives = MAX_LIVES;
    invulnTicks = 0;
    heroCollided = false;
    shotFiredFlag = false;
    break;

  case P_ALIVE:
    moveHero(true);
    break;

  case P_ROOTED:
    // Firing plants the hero: no movement this tick
    break;

  case P_HIT:
    // Runs for exactly one tick: lose a life, start invulnerability,
    // and tell the Gun SM to jam
    heroCollided = false;
    shotFiredFlag = false;
    lives--;
    invulnTicks = INVULN_TICKS;
    playerHitFlag = true;
    break;

  case P_INVULN:
    // Can still move (but not onto the goal column), and collisions don't
    // count. Firing still roots the hero, without leaving INVULN.
    if (shotFiredFlag)
      shotFiredFlag = false;
    else
      moveHero(false);
    invulnTicks--;
    break;

  case P_GOAL:
    // Runs for one tick: award the bonus, send the hero back to the left
    // edge, and tell the Enemy SM to start the next stage
    score += STAGE_BONUS;
    hero.x = 0;
    invulnTicks = 0;
    stageUpFlag = true;
    break;

  case P_DEAD:
    playerDeadFlag = true;
    break;
  }
}

// ============================================================================
//  GUN State Machine
//  INIT -> READY ; READY -> OVERHEAT (heat >= MAX) ; OVERHEAT -> READY (heat 0)
//  any -> JAM (player hit) ; JAM -> READY (jam timer done)
// ============================================================================
void tickGun(void) {
  if (gameState != GAME_PLAY)
    return;

  // Transitions
  if (resetRequest) {
    gunState = GUN_INIT;
  } else if (playerHitFlag) {
    // Highest priority: getting hit jams the gun from any state
    playerHitFlag = false;
    jamTicks = JAM_TICKS;
    gunState = GUN_JAM;
  } else {
    switch (gunState) {
    case GUN_INIT:
      gunState = GUN_READY;
      break;

    case GUN_READY:
      if (heat >= MAX_HEAT)
        gunState = GUN_OVERHEAT;
      break;

    case GUN_OVERHEAT:
      if (heat <= 0)
        gunState = GUN_READY;
      break;

    case GUN_JAM:
      if (jamTicks <= 0)
        gunState = GUN_READY;
      break;
    }
  }

  // Actions
  switch (gunState) {
  case GUN_INIT:
    heat = 0;
    jamTicks = 0;
    fireRequest = false;
    for (int r = 0; r < NUM_ROWS; r++)
      for (int c = 0; c < NUM_COLS; c++)
        bullets[r][c] = false;
    break;

  case GUN_READY:
    if (fireRequest) {
      fireRequest = false;
      bullets[hero.y][hero.x] = true; // moved right by tickBullets()
      heat += HEAT_PER_SHOT;
      shotFiredFlag = true; // tell the Player SM to root the hero
    }
    heat -= READY_COOL;
    break;

  case GUN_OVERHEAT:
    fireRequest = false; // presses are ignored
    heat -= OVERHEAT_COOL;
    break;

  case GUN_JAM:
    fireRequest = false; // presses are ignored
    jamTicks--;
    heat -= READY_COOL;
    break;
  }

  if (heat < 0)
    heat = 0;
}

// Bullets aren't a state machine: they just advance every tick
void tickBullets(void) {
  if (gameState != GAME_PLAY)
    return;
  moveBullets();
}

// ============================================================================
//  ENEMY / STAGE State Machine
//  INIT -> STAGE ; STAGE -> RUN (banner done, enemy line + Ys placed) ;
//  RUN -> STAGE (hero reached goal, stage++) | BREACH (enemy hit column 0)
// ============================================================================
void tickEnemies(void) {
  if (gameState != GAME_PLAY)
    return;

  // Transitions
  if (resetRequest) {
    enemyState = E_INIT;
  } else {
    switch (enemyState) {
    case E_INIT:
      enemyState = E_STAGE;
      break;

    case E_STAGE:
      if (bannerTicks <= 0) {
        // Placed when the banner ends so they don't cover the banner text
        spawnStartingLine();
        spawnArmoredEnemies();
        enemyState = E_RUN;
      }
      break;

    case E_RUN:
      if (stageUpFlag) {
        stageUpFlag = false;
        stage++;
        startStage(); // harder settings, board cleared, banner reset
        enemyState = E_STAGE;
      } else if (enemyAtLeftEdge()) {
        enemyState = E_BREACH;
      }
      break;

    case E_BREACH:
      break; // waits for the Game SM to reset it
    }
  }

  // Actions
  switch (enemyState) {
  case E_INIT:
    stage = 1;
    startStage();
    break;

  case E_STAGE:
    stageUpFlag = false; // ignore goals reached during the banner
    bannerTicks--;
    break;

  case E_RUN:
    stepEnemies();
    break;

  case E_BREACH:
    breachFlag = true;
    break;
  }
}

// ============================================================================
//  Rendering: builds the screen buffer from every state machine's data
// ============================================================================
void render(void) {
  int col;
  clearScreen(&screen);

  // Scoreboard
  if (gameState == GAME_OVER) {
    drawText(&screen, 0, 6, "GAME OVER");
    col = drawText(&screen, 1, 3, "SCORE ");
    drawNumber(&screen, 1, col, score);
    col = drawText(&screen, 2, 3, "HIGH  ");
    drawNumber(&screen, 2, col, highScore);
    if (newHighScore)
      drawText(&screen, 3, 2, "NEW HIGH SCORE!");
    else
      drawText(&screen, 3, 2, "FIRE TO RESTART");
    return;
  }

  // Stage banner (drawn first so the hero and bullets stay visible over it)
  if (enemyState == E_STAGE) {
    col = drawText(&screen, 1, 6, "STAGE ");
    drawNumber(&screen, 1, col, (unsigned long)stage);
    col = drawText(&screen, 2, 4, "SCORE ");
    drawNumber(&screen, 2, col, score);
  }

  for (int r = 0; r < NUM_ROWS; r++) {
    for (int c = 0; c < NUM_COLS; c++) {
      if (enemies[r][c] == ENEMY_X)
        screen.cells[r][c] = 'X';
      else if (enemies[r][c] != EMPTY)
        screen.cells[r][c] = 'Y';
      if (bullets[r][c])
        screen.cells[r][c] = '-';
    }
  }

  // Hero blinks while invulnerable (hidden on odd ticks)
  if (!(playerState == P_INVULN && (invulnTicks & 1)))
    screen.cells[hero.y][hero.x] = 'O';
}

void onBoot(void) {
  WDTCTL = WDTPW | WDTHOLD; // Stop watchdog timer

  // Configure P1.7 for UART TX
  P1SEL0 |= BIT7;
  P1SEL1 &= ~BIT7;

  // Configure UART A0 (9600 baud from 1 MHz SMCLK)
  UCA0CTLW0 |= UCSWRST;
  UCA0CTLW0 |= UCSSEL__SMCLK;
  UCA0BRW = 104;
  UCA0MCTLW = 0xD600;
  UCA0CTLW0 &= ~UCSWRST;

  // Configure P1.2 and P1.3 for analog input (joystick)
  P1SEL0 |= BIT2 | BIT3;
  P1SEL1 |= BIT2 | BIT3;

  // Configure ADC (12-bit)
  ADCCTL0 = ADCSHT_2 | ADCON;
  ADCCTL1 = ADCSHP;
  ADCCTL2 = ADCRES_2;

  // Configure SW2 (P3.5) as fire button
  P3DIR &= ~BIT5; // Input
  P3IES &= ~BIT5; // Interrupt on low-to-high edge
  P3IFG &= ~BIT5; // Clear interrupt flag
  P3IE |= BIT5;   // Enable interrupt

  PM5CTL0 &= ~LOCKLPM5; // Unlock GPIO

  // Initialize LCD
  __delay_cycles(100000);
  setLCDSize();
  autoscroll_off();
  __delay_cycles(500000);
  clear_screen();
  __delay_cycles(100000);

  // Timer B0: SMCLK / 8 = 125 kHz, 31250 counts = 250 ms tick
  TB0CCR0 = 31249;
  TB0CCTL0 = CCIE;
  TB0CTL = TBSSEL__SMCLK | ID__8 | MC__UP | TBCLR;

  __enable_interrupt();
}

// ============================================================================
//  Main
// ============================================================================
int main(void) {
  onBoot();

  clearScreen(&screen);
  clearScreen(&previousScreen); // matches the LCD, which was just cleared

  while (1) {
    // Sleep in LPM0 until the Timer B0 ISR wakes the CPU.
    // Interrupts are disabled while checking the flag so a tick that
    // arrives between the check and the sleep is not missed.
    __disable_interrupt();
    if (!tickFlag) {
      __bis_SR_register(LPM0_bits | GIE); // sleep (interrupts re-enabled)
    } else {
      __enable_interrupt();
    }

    if (!tickFlag)
      continue;
    tickFlag = false;

    joystick = pollJoystick();

    // Concurrent state machines, all on the same tick
    tickGame();
    tickPlayer();
    resolveCollisions(); // hero moved
    tickGun();
    tickBullets();
    tickEnemies();
    resolveCollisions(); // enemies moved

    render();
    printScreen(&screen);

    resetRequest = false; // reset lasts exactly one tick

    // Debounce: re-arm the fire button only once per tick
    P3IFG &= ~BIT5;
    P3IE |= BIT5;
  }
}

// ============================================================================
//  Interrupt Service Routines
// ============================================================================

// 250 ms game tick: set the flag and wake the CPU from LPM0
#pragma vector = TIMER0_B0_VECTOR
__interrupt void Timer_B0_ISR(void) {
  tickFlag = true;
  __bic_SR_register_on_exit(LPM0_bits);
}

// Fire button: latch the request and disable the interrupt until the next
// tick so switch bounce can't produce multiple shots
#pragma vector = PORT3_VECTOR
__interrupt void Port_3_ISR(void) {
  if (P3IFG & BIT5) {
    fireRequest = true;
    P3IE &= ~BIT5;
    P3IFG &= ~BIT5;
  }
}
