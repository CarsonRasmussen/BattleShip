/** !
 * Battleship implementation
 *
 * @file battleship.c
 *
 * @author Jacob Smith
 */

// headers
#include <stdbool.h> // adds bool, true and false
#include <stddef.h> // adds size_t
#include <string.h> // adds memcpy, memset, strncpy and strlen
#include "tmpl.h"

#define SWITCH_IDR ( GPIOC->IDR )
#define SW_LAYER_MASK ( 1u << 0 )
#define BUTTON_PIN ( 10 )// PC10  confirm / place / fire
#define BUTTON2_PIN ( 11 )
#define DEBUG_LEDS ( 0 )
#define DEBOUNCE_MS ( 20 )// pushbutton debounce time
#define SCROLL_MS ( 200 ) // marquee scroll speed (ms per character)
#define POT_X  ( 0 ) // _pa[0] <- PA1 -> cursor column
#define POT_Y  ( 1 ) // _pa[1] <- PA2 -> cursor row

#define SINGLE_BOATS ( 3 ) // single segment boats per player
#define DOUBLE_BOATS ( 2 )// double segment boats per player
#define MESSAGE_MAX ( 32 ) // longest marquee message

typedef struct // one segment on a map
{
	int layer; // 0 -> horizontal map, 1 -> vertical map
	int row; // row of the segment
	int col; // column of the segment
} seg_cell;

typedef struct // debounce data for one pushbutton
{
	bool raw; // the last raw reading
	unsigned int t; // the time the raw reading last changed
} debounce_t;

// forward declarations
static void poll_switches ( void ); // adds poll switches
static void poll_potentiometers ( void ); // adds poll potentiometers
static void store_message ( const char *p_message ); // adds store message

static fn_state state_start; // adds the title screen state
static fn_state state_p1_place; // adds the player 1 placement state
static fn_state state_p2_place; // adds the player 2 placement state
static fn_state state_p1_turn; // adds the player 1 turn state
static fn_state state_p2_turn; // adds the player 2 turn state
static fn_state state_result; // adds the game over state

static void announce ( const char *p_message, bool loop ); // adds announce
static bool button_pressed ( void ); // adds button pressed
static void publish_view ( void ); // adds publish view
static bool message_busy ( void ); // adds message busy
static void cursor_update ( void ); // adds cursor update
static int  cursor_cells ( int span, seg_cell cells[2] ); // adds cursor cells
static unsigned char *cell_ptr ( map *p_map, seg_cell c ); // adds cell ptr
static void place_step ( int p ); // adds place step
static void turn_step ( int shooter ); // adds turn step
static void sound_place ( void ); // adds the placement sound
static void sound_hit ( void ); // adds the hit sound
static void sound_miss ( void ); // adds the miss sound
static void sound_win ( void ); // adds the winner song
static void sound_title ( void ); // adds the title tune

// data
static fn_state *_pfn_states[] =
{
	[STATE_START]    = state_start,
	[STATE_P1_PLACE] = state_p1_place,
	[STATE_P2_PLACE] = state_p2_place,
	[STATE_P1_TURN]  = state_p1_turn,
	[STATE_P2_TURN]  = state_p2_turn,
	[STATE_RESULT]   = state_result,
};

struct
{
	unsigned short sw;     // the switches (16 switches -> 16 bits -> short)
	unsigned short ld;     // the led's (16 leds -> 16 bits -> short)
	bool pc10;             // true IF PC10 is down ELSE false
	bool pc11;             // true IF PC11 is down ELSE false
	unsigned short _pa[3]; // raw potentiometer values (3 potentiometers -> 3 values -> array of 3 shorts)
	unsigned int time;     // the time (in ms) since the board started (incremented by timer interrupt)
}
device_state =
{
	.sw   = 0,
	.ld   = 0,
	.pc10 = false,
	.pc11 = false,
	._pa  =
	{
		0, // <- PA1
		0, // <- PA2
		0, // <- PA3
	},
};

// player data
player players[PLAYER_QUANTITY]  =
{

	// player A's data
	[PLAYER_A] =
	{

		// player A's maps
		.maps =
		{

			// player A's ship map is empty when the game starts
			[SHIP] =
			{
				.horizontal =
				{
					{ STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, },
					{ STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, },
					{ STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, },
				},
				.vertical =
				{
					{ STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, },
					{ STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, STILL, },
				},
			},

			// player A's shot map is empty when the game starts
			[SHOT] =
			{
				.horizontal = { 0 },
				.vertical   = { 0 },
			}
		}

	},

	// Player B's data
	[PLAYER_B] =
	{

		// player B's maps
		.maps =
		{

			// player B's ship map is empty when the game starts
			[SHIP] =
			{
				.horizontal = { 0 },
				.vertical   = { 0 },
			},

			// player B's shot map is empty when the game starts
			[SHOT] =
			{
				.horizontal = { 0 },
				.vertical   = { 0 },
			}
		},
	},
};

static map view_map; // the view the game logic is building
static map view_shown;  // the finished view that the display interrupt draws (when no message is scrolling)
static bool state_fresh = true;// true on the first update of a new state
static bool state_done = false;  // set by a state when it wants to move on
static bool game_won = false; // set when the last boat segment is hit
static int  winner = PLAYER_A;// valid when game_won is true

static int cur_layer = 0;
static int cur_row = 0; // cursor row
static int cur_col = 0; // cursor column

static volatile bool pc10_edge = false; // set (in the interrupt) on each debounced press of PC10

static char msg_buf[MESSAGE_MAX]; // the message being scrolled
static volatile int  msg_len  = 0; // length of the message
static volatile int  msg_pos = 0; // scroll position
static volatile bool msg_active = false; // true while a message is showing
static volatile bool msg_loop = false; // true to repeat the message forever
static volatile unsigned int msg_last = 0; // time of the last scroll step

enum
{
	sA = SEG7_TOP,
	sB = SEG7_TOP_RIGHT,
	sC = SEG7_BOTTOM_RIGHT,
	sD = SEG7_BOTTOM,
	sE = SEG7_BOTTOM_LEFT,
	sF = SEG7_TOP_LEFT,
	sG = SEG7_MIDDLE,
};

static const unsigned char font_digits[10] = // segments for 0-9
{
	sA|sB|sC|sD|sE|sF, // 0
	sB|sC, // 1
	sA|sB|sD|sE|sG,// 2
	sA|sB|sC|sD|sG,// 3
	sB|sC|sF|sG, // 4
	sA|sC|sD|sF|sG, // 5
	sA|sC|sD|sE|sF|sG, // 6
	sA|sB|sC,// 7
	sA|sB|sC|sD|sE|sF|sG, // 8
	sA|sB|sC|sD|sF|sG,// 9
};

static const unsigned char font_letters[26] = // segments for A-Z
{
	sA|sB|sC|sE|sF|sG, // A
	sC|sD|sE|sF|sG,// B
	sA|sD|sE|sF,  // C
	sB|sC|sD|sE|sG,  // D
	sA|sD|sE|sF|sG,// E
	sA|sE|sF|sG, // F
	sA|sC|sD|sE|sF,  // G
	sB|sC|sE|sF|sG,// H
	sE|sF,  // I
	sB|sC|sD|sE,// J
	sB|sC|sE|sF|sG, // K
	sD|sE|sF,  // L
	sA|sB|sC|sE|sF,// M
	sC|sE|sG, // N
	sA|sB|sC|sD|sE|sF, // O
	sA|sB|sE|sF|sG,  // P
	sA|sB|sC|sF|sG,  // Q
	sE|sG,  // R
	sA|sC|sD|sF|sG, // S
	sD|sE|sF|sG, // T
	sB|sC|sD|sE|sF, // U
	sB|sC|sD|sE|sF, // V
	sB|sC|sD|sE|sF, // W
	sB|sC|sE|sF|sG, // X
	sB|sC|sD|sF|sG, // Y
	sA|sB|sD|sE|sG, // Z
};

static unsigned char font ( char c ) // returns the segments to light for one character
{
	if ( c >= 'a' && c <= 'z' ) c = (char) ( c - 'a' + 'A' );
	if ( c >= 'A' && c <= 'Z' ) return font_letters[c - 'A'];
	if ( c >= '0' && c <= '9' ) return font_digits[c - '0'];
	if ( c == '-' )             return sG;
	return 0;
}

extern void input_poll ( void )
{

	// poll the switches
	poll_switches();

	// poll the potentiometers
	poll_potentiometers();

#if DEBUG_LEDS // only when testing
	GPIOD->ODR = ( GPIOD->ODR & 0xFFFF0000u ) | ( GPIOC->IDR & 0xFFFFu ); // debug: show the raw switch / button pins on the LEDs
#endif // DEBUG_LEDS

	// done
	return;
}

static bool debounce ( debounce_t *p, bool sample, bool level ) // returns the new (debounced) level of a pushbutton
{
	if ( sample != p->raw ) // the reading changed -> restart the timer
	{
		p->raw = sample; // remember the new reading
		p->t   = device_state.time; // and when it changed
	}
	else if ( sample != level && ( device_state.time - p->t ) >= DEBOUNCE_MS ) // steady long enough
		level = sample; // accept the new level

	return level; // the debounced level
}

static void poll_switches ( void ) // stores the switches and the debounced pushbuttons
{

	static debounce_t db10, db11; // debounce data for PC10 and PC11
	static bool initialized = false; // true after the pull-ups are set
	static bool idle_known  = false; // true once the resting levels are learned
	static bool idle10, idle11; // the level each pushbutton rests at

	bool raw10, raw11, pc10, pc11; // raw and debounced button levels

	if ( !initialized ) // first call: weak pull-ups on PC10 / PC11 so the pins never float
	{
		RCC->AHB1ENR |= RCC_AHB1ENR_GPIOCEN; // clock for port C
		GPIOC->PUPDR  = ( GPIOC->PUPDR & ~( ( 3u << ( BUTTON_PIN * 2 ) ) | ( 3u << ( BUTTON2_PIN * 2 ) ) ) )
		              |                   ( ( 1u << ( BUTTON_PIN * 2 ) ) | ( 1u << ( BUTTON2_PIN * 2 ) ) ); // pull-ups on PC10 and PC11
		initialized = true;
	}

	device_state.sw = (unsigned short) SWITCH_IDR; // store the state of the switches in device_state.sw

	raw10 = ( ( GPIOC->IDR >> BUTTON_PIN  ) & 1 ) != 0; // raw PC10
	raw11 = ( ( GPIOC->IDR >> BUTTON2_PIN ) & 1 ) != 0; // raw PC11

	if ( !idle_known )
	{
		if ( device_state.time >= 100 ) // the buttons have settled
		{
			idle10 = raw10; // PC10 resting level
			idle11 = raw11; // PC11 resting level
			idle_known = true; // done learning
		}
		return; // no presses until the levels are known
	}

	pc10 = debounce( &db10, raw10 != idle10, device_state.pc10 );
	pc11 = debounce( &db11, raw11 != idle11, device_state.pc11 );

	if ( pc10 && !device_state.pc10 )
		pc10_edge = true; // flag the press

	device_state.pc10 = pc10; // store PC10
	device_state.pc11 = pc11; // store PC11

	// done
	return;
}

static void adc_init ( void ) // one-time ADC1 setup for PA1..PA3
{
	RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN; // clock for port A
	RCC->APB2ENR |= RCC_APB2ENR_ADC1EN; // clock for ADC1

	GPIOA->MODER |= ( 3u << ( 1 * 2 ) ) | ( 3u << ( 2 * 2 ) ) | ( 3u << ( 3 * 2 ) ); // PA1, PA2, PA3 -> analog mode

	ADC1->CR2 &= ~ADC_CR2_ADON; // ADC must be off while its clock prescaler changes

	ADC->CCR = ( ADC->CCR & ~ADC_CCR_ADCPRE ) | ADC_CCR_ADCPRE_0;

	ADC1->SMPR2 |= ( 7u << 3 ) | ( 7u << 6 ) | ( 7u << 9 ); // long sample time on channels 1, 2, 3

	ADC1->CR2 |= ADC_CR2_ADON; // turn the ADC on
}

static unsigned short adc_read ( unsigned int channel ) // reads one ADC channel
{

	unsigned int timeout = 20000; // limit so the wait can never hang

	ADC1->SQR3 = channel; // one conversion, on the requested channel
	ADC1->CR2 |= ADC_CR2_SWSTART; // start the conversion

	while ( !( ADC1->SR & ADC_SR_EOC ) && timeout-- ); // wait for the end of the conversion

	return (unsigned short) ADC1->DR; // reading DR clears EOC
}

static void poll_potentiometers ( void ) // stores each potentiometer in device_state._pa
{

	static bool initialized = false; // true after the ADC is set up

	if ( !initialized ) // first call
	{
		adc_init(); // set up the ADC
		initialized = true; // only do this once
	}

	for ( unsigned int i = 0; i < 3; i++ ) // store each potentiometer in the matching index of device_state._pa
		device_state._pa[i] = adc_read( i + 1 ); // PA1 -> ADC channel 1

	// done
	return;
}

extern void timer_step ( void )
{

	// increment the time
	device_state.time++;

	// done
	return;
}

static void store_message ( const char *p_message ) // copies a message into the marquee buffer
{
	strncpy( msg_buf, p_message, MESSAGE_MAX - 1 ); // copy the text (cut to fit)
	msg_buf[MESSAGE_MAX - 1] = '\0'; // always end with a null
	msg_len = (int) strlen( msg_buf ); // remember the length
}

static void announce ( const char *p_message, bool loop ) // scrolls a message across the displays
{
	msg_active = false; // stop the old message first
	store_message( p_message ); // load the new text
	msg_loop = loop; // repeat or play once
	msg_pos  = 0; // start at the right edge
	msg_last = device_state.time; // restart the scroll timer
	msg_active = true; // start showing it
}

static bool message_busy ( void ) // true while a message is showing
{
	return msg_active; // the marquee flag
}

static bool seg_lit ( unsigned char v, bool dim, bool blink ) // returns true if this segment is lit right now
{
	switch ( v )
	{
		case HIT: return true;  // hits are always on
		case MISS: return dim;   // misses are on every other refresh
		case CURSOR: return blink; // the cursor blinks
		default:  return false; // empty segments are off
	}
}

static unsigned char board_segments ( const map *p_map, unsigned int i, bool dim, bool blink ) // returns the segments to light on one digit
{

	unsigned char seg = 0; // the segments to light

	if ( seg_lit( p_map->horizontal[0][i], dim, blink ) ) seg |= SEG7_TOP; // Use the first row for the top bar.
	if ( seg_lit( p_map->horizontal[1][i], dim, blink ) ) seg |= SEG7_MIDDLE; // The next row is the middle bar.
	if ( seg_lit( p_map->horizontal[2][i], dim, blink ) ) seg |= SEG7_BOTTOM; // The last row is the bottom bar.

	if ( seg_lit( p_map->vertical[0][2 * i],     dim, blink ) ) seg |= SEG7_TOP_LEFT; // Use the first column in the pair for the upper left.
	if ( seg_lit( p_map->vertical[0][2 * i + 1], dim, blink ) ) seg |= SEG7_TOP_RIGHT; // The next column is the upper right.
	if ( seg_lit( p_map->vertical[1][2 * i],     dim, blink ) ) seg |= SEG7_BOTTOM_LEFT; // Use the same left column on the lower row.
	if ( seg_lit( p_map->vertical[1][2 * i + 1], dim, blink ) ) seg |= SEG7_BOTTOM_RIGHT; // Use the right column for the lower right.

	return seg;
}

extern void draw_board ( map _map ) // lights one digit per call (call every 1 ms) and shows the marquee while a message is active
{

	static unsigned char digit = 0; // which digit is lit this call

	bool should_dim   = ( (device_state.time / 8) % 2 == 0 ); // lit every other refresh -> 50%
	bool should_blink = ( (device_state.time / 250) % 2 == 0 ); // cursor blink
	unsigned char seg = 0; // the segments for this digit

	if ( msg_active && digit == 0 && ( device_state.time - msg_last ) >= SCROLL_MS ) // time to scroll
	{
		msg_last = device_state.time; // restart the scroll timer

		if ( ++msg_pos >= msg_len + 8 ) // the message has left the display
		{
			if ( msg_loop ) // repeating message
				msg_pos = 0; // start over
			else
				msg_active = false; // message finished
		}
	}

	if ( msg_active ) // show the marquee instead of the board
	{

		int idx = msg_pos - 8 + (int) digit; // the character on this digit (enters from the right)

		if ( idx >= 0 && idx < msg_len ) // inside the message
			seg = font( msg_buf[idx] ); // look up the character
	}
	else
		seg = board_segments( &_map, digit, should_dim, should_blink ); // draw the board image

	GPIOE->ODR = 0xFF00 | (unsigned char) ~seg; // write this digit to the seven segment display
	GPIOE->ODR &= ~( 1 << ( ( 7 - digit ) + 8 ) ); // enable only this digit

	digit = ( digit + 1 ) % 8; // next digit

	// done
	return;
}

extern void display_step ( void ) // draws the current game view
{
	draw_board( view_shown ); // draw one digit of the finished view
	return; // done
}

static void publish_view ( void ) // hands the finished view to the display interrupt in one piece
{
	__disable_irq(); // the display interrupt must not see a half-copied view
	view_shown = view_map; // copy the finished view
	__enable_irq(); // interrupts back on
}

static bool button_pressed ( void ) // returns true once per press of PC10
{
	bool r = pc10_edge; // was there a press?
	pc10_edge = false; // consume it
	return r; // report it
}

static int pot_to_index ( unsigned short raw, int count, int prev ) // maps a raw 12 bit pot value to 0..count-1
{

	int idx = ( (int) raw * count ) / 4096; // the cell the pot value falls in
	int width, lo, margin; // cell width, cell start and hysteresis

	if ( idx >= count ) // clamp the top edge
		idx = count - 1; // last cell

	if ( prev < 0 || prev >= count ) // no usable previous cell
		return idx;

	width  = 4096 / count; // pot counts per cell
	lo     = prev * width; // start of the previous cell
	margin = width / 6; // extra room before changing cells

	if ( (int) raw + margin >= lo && (int) raw < lo + width + margin ) // still (nearly) inside the previous cell -> stay
		return prev; // keep the old cell

	return idx; // moved to a new cell
}

static void cursor_update ( void ) // reads the slider and pots into the cursor position
{

	cur_layer = ( device_state.sw & SW_LAYER_MASK ) ? 1 : 0; // the switch picks the map the cursor is on

	cur_col = pot_to_index( device_state._pa[POT_X], cur_layer ? 16 : 8, cur_col ); // horizontal map has 8 columns, vertical map has 16
	cur_row = pot_to_index( device_state._pa[POT_Y], cur_layer ? 2  : 3, cur_row ); // horizontal map has 3 rows, vertical map has 2
}

static unsigned char *cell_ptr ( map *p_map, seg_cell c ) // returns a pointer to one segment of a map
{
	return c.layer ?  &p_map->vertical[c.row][c.col] : &p_map->horizontal[c.row][c.col]; // vertical or horizontal map
}

static int cursor_cells ( int span, seg_cell cells[2] ) // fills in the segments under the cursor for a boat of 1 or 2 segments and returns how many
{

	cells[0].layer = cur_layer;
	cells[0].row   = cur_row;
	cells[0].col   = cur_col;

	if ( span == 1 ) // single boat -> just the segment under the cursor
		return 1; // one segment

	if ( cur_layer == 0 ) // horizontal double: the segment and its right neighbour
	{
		if ( cells[0].col > 6 ) // keep the neighbour on the display
			cells[0].col = 6; // last valid start

		cells[1].layer = 0;
		cells[1].row   = cells[0].row;
		cells[1].col   = cells[0].col + 1;
	}
	else // vertical double: top and bottom segment of one column
	{
		cells[0].row = 0; // top segment

		cells[1].layer = 1;
		cells[1].row   = 1;
		cells[1].col   = cells[0].col;
	}

	return 2; // two segments
}

static const Music sfx_title[] = // title tune, entries are { note, size, tempo, space, end } (length = tempo / size ms)
{
	{ G4,   _8th,    1200, 20, 0 },
	{ G4,   _8th,    1200, 20, 0 },
	{ C5,   quarter, 1200, 20, 0 },
	{ E5,   _8th,    1200, 20, 0 },
	{ D5,   _8th,    1200, 20, 0 },
	{ C5,   quarter, 1200, 20, 0 },
	{ G4,   half,    1200, 30, 0 },
	{ rest, quarter, 1200, 0, 1 }, // silent rest, end = 1 (the engine repeats the last entry)
};

static const Music sfx_place[] = // placement click
{
	{ C6,   _16th, 1200, 10, 0 },
	{ rest, quarter, 1200, 0, 1 }, // silent rest, end = 1
};

static const Music sfx_hit[] = // explosion
{
	{ G2,   _16th, 1200, 0, 0 },
	{ F2,   _16th, 1200, 0, 0 },
	{ E2,   _16th, 1200, 0, 0 },
	{ D2,   _16th, 1200, 0, 0 },
	{ C2,   _8th,  1200, 0, 0 },
	{ rest, quarter, 1200, 0, 1 }, // silent rest, end = 1 (the engine repeats the last entry)
};

static const Music sfx_miss[] = // splash: quick falling blips
{
	{ C6,   _32nd, 1200, 5, 0 },
	{ G5,   _32nd, 1200, 5, 0 },
	{ E5,   _16th, 1200, 10, 0 },
	{ rest, quarter, 1200, 0, 1 }, // silent rest, end = 1 (the engine repeats the last entry)
};

static const Music sfx_win[] = // victory fanfare
{
	{ C4,   _8th,    1200, 20, 0 },
	{ E4,   _8th,    1200, 20, 0 },
	{ G4,   _8th,    1200, 20, 0 },
	{ C5,   quarter, 1200, 20, 0 },
	{ G4,   _8th,    1200, 20, 0 },
	{ C5,   half,    1200, 30, 0 },
	{ rest, quarter, 1200, 0, 1 }, // silent rest, end = 1 (the engine repeats the last entry)
};

static void play_sfx ( const Music *p_notes, int count ) // plays a short song
{
	Music_ON = 0; // stop whatever is playing
	memcpy( Song, p_notes, (size_t) count * sizeof( Music ) ); // load the song
	INDEX  = 0; // start at the first note
	COUNT = 0; // restart the note timer
	TONE  = 0; // silent until the first note
	Save_Note = Song[0].note; // the note the vibrato works around
	Music_ON  = 1; // start playing
}

static void sound_title( void ) { play_sfx( sfx_title,sizeof( sfx_title ) / sizeof( Music ) ); } // plays the title tune
static void sound_place( void ) { play_sfx( sfx_place, sizeof( sfx_place ) / sizeof( Music ) ); } // plays the placement click
static void sound_hit ( void ) { play_sfx( sfx_hit,sizeof( sfx_hit ) / sizeof( Music ) ); } // plays the explosion
static void sound_miss ( void ) { play_sfx( sfx_miss, sizeof( sfx_miss ) / sizeof( Music ) ); } // plays the splash
static void sound_win ( void ) { play_sfx( sfx_win, sizeof( sfx_win )  / sizeof( Music ) ); } // plays the victory fanfare

extern void game_logic ( void )
{

	// static data
	static int state = STATE_START;

	int previous = state; // the state before this update

	// update
	_pfn_states[state]();

	// state transition
	switch (state)
	{
		case STATE_START:
			if ( state_done ) // PC10 was pressed
				state = STATE_P1_PLACE;
			break;

		// player 1 places boats
		case STATE_P1_PLACE:

			// transition
			if ( state_done ) // player 1 has placed every boat
				state = STATE_P2_PLACE;

			break;

		// player 2 places boats
		case STATE_P2_PLACE:

			// transition
			if ( state_done ) // player 2 has placed every boat
				state = STATE_P1_TURN; // was STATE_P2_PLACE, which never left this state

			break;

		// player 1 takes a shot
		case STATE_P1_TURN:

			// transition
			if ( state_done ) // the shot is finished
				state = game_won ? STATE_RESULT : STATE_P2_TURN; // game over or player 2's turn

			break;

		// player 2 takes a shot
		case STATE_P2_TURN:

			// transition
			if ( state_done ) // the shot is finished
				state = game_won ? STATE_RESULT : STATE_P1_TURN; // game over or player 1's turn

			break;

		// game over
		case STATE_RESULT:
			if ( state_done ) // PC10 was pressed
				state = STATE_START;
			break;

		// unknown state -> reset
		default:
			state = STATE_START;
			break;
	}

	if ( state != previous ) // the state changed
	{
		state_fresh = true; // the new state initializes itself
		state_done  = false; // and has not finished yet
	}

	// done
	return;
}

void state_start ( void ) // title screen
{

	if ( state_fresh ) // entering the title screen -> wipe the previous game
	{
		state_fresh = false; // only once per entry

		memset( players, 0, sizeof( players ) ); // wipe both players' maps
		memset( &view_map, 0, sizeof( view_map ) ); // clear the board view
		publish_view(); // show the empty view
		game_won = false; // nobody has won yet
		winner   = PLAYER_A; // default winner

		announce( "BATTLESHIP", true ); // scroll the name of the game until someone presses PC10
		sound_title(); // play the title tune
	}

	if ( button_pressed() ) // PC10 starts the game
		state_done = true; // move on to placement

	// done
	return;
}

static void place_step ( int p ) // player 'p' places 3 single boats, then 2 double boats
{

	static int singles_left, doubles_left; // boats still to place

	map *p_ships = &players[p].maps[SHIP]; // this player's ship map
	seg_cell cells[2]; // the segments under the cursor
	int span, n; // boat size and number of segments

	if ( state_fresh ) // first update after entering
	{
		state_fresh = false; // only once per entry

		singles_left = SINGLE_BOATS; // 3 single boats to place
		doubles_left = DOUBLE_BOATS; // 2 double boats to place
		players[p].boats = 0; // no segments placed yet

		announce( p == PLAYER_A ? "P1 PLACE" : "P2 PLACE", false ); // say whose turn it is to place
	}

	if ( message_busy() ) // wait for the announcement to finish
	{
		if ( button_pressed() ) // a press skips the announcement
			msg_active = false; // stop the message
		return; // done for now
	}

	span = ( singles_left > 0 ) ? 1 : 2; // singles first, then doubles

	cursor_update(); // where is the cursor
	n = cursor_cells( span, cells ); // the segments the boat would cover

	view_map = *p_ships; // show this player's boats with the blinking cursor on top

	for ( int i = 0; i < n; i++ ) // every segment under the cursor
		*cell_ptr( &view_map, cells[i] ) = CURSOR; // blink it

	publish_view(); // show the finished view, cursor included

	if ( button_pressed() ) // PC10 places the boat if every segment it needs is empty
	{

		bool free_spot = true; // true while every needed segment is empty

		for ( int i = 0; i < n; i++ ) // check each segment
			if ( *cell_ptr( p_ships, cells[i] ) != STILL ) // already taken
				free_spot = false; // cannot place here

		if ( !free_spot ) // the boat does not fit here
			sound_miss(); // splash, so the press is not silent

		if ( free_spot ) // the boat fits
		{
			for ( int i = 0; i < n; i++ ) // every segment of the boat
				*cell_ptr( p_ships, cells[i] ) = HIT; // a boat segment is drawn at 100%

			players[p].boats += n; // count the new segments

			if ( span == 1 ) // placed a single boat
				singles_left--; // one less single to place
			else
				doubles_left--; // one less double to place

			sound_place(); // click

			if ( singles_left == 0 && doubles_left == 0 ) // all boats down
				state_done = true;
		}
	}

	return; // done
}

void state_p1_place ( void ) // player 1 places boats
{
	place_step( PLAYER_A ); // run the placement for player 1
	// done
	return;
}

void state_p2_place ( void ) // player 2 places boats
{
	place_step( PLAYER_B ); // run the placement for player 2
	// done
	return;
}

static void turn_step ( int shooter ) // 'shooter' fires one shot at the other player
{

	static bool fired; // true after the shot is taken

	int target = ( shooter == PLAYER_A ) ? PLAYER_B : PLAYER_A; // the player being shot at
	map *p_shots = &players[target].maps[SHOT]; // shots fired at the target so far
	map *p_ships = &players[target].maps[SHIP]; // the target's boats
	seg_cell cell; // the segment under the cursor

	if ( state_fresh ) // first update after entering
	{
		state_fresh = false; // only once per entry
		fired = false; // no shot yet

		announce( shooter == PLAYER_A ? "P1 TURN" : "P2 TURN", false ); // say whose turn it is
	}

	if ( message_busy() ) // wait for the announcement
	{
		if ( button_pressed() ) // a press skips the message
			msg_active = false; // stop the message
		return; // done for now
	}

	if ( fired ) // shot taken and result shown -> next player
	{
		state_done = true; // hand over to the other player
		return; // done
	}

	cursor_update(); // where is the cursor?
	cursor_cells( 1, &cell ); // a shot covers one segment

	view_map = *p_shots; // show the shots so far against the opponent, with the cursor on top
	*cell_ptr( &view_map, cell ) = CURSOR; // blink the cursor

	publish_view(); // show the finished view, cursor included

	if ( pc10_edge && *cell_ptr( p_shots, cell ) != STILL ) // PC10 on a segment that was already shot
	{
		pc10_edge = false; // use up the press
		sound_miss(); // splash, so the press is not silent
	}

	if ( button_pressed() && *cell_ptr( p_shots, cell ) == STILL ) // PC10 fires, but only at a segment that has not been shot before
	{

		bool hit = ( *cell_ptr( p_ships, cell ) != STILL ); // true if a boat is there

		*cell_ptr( p_shots, cell ) = hit ? HIT : MISS; // record the shot
		fired = true; // the shot is taken

		if ( hit ) // a boat was hit
		{
			players[target].boats--; // one less segment afloat
			sound_hit(); // explosion

			if ( players[target].boats <= 0 ) // that was the last boat segment
			{
				game_won = true; // the game is over
				winner   = shooter; // the shooter wins
			}

			announce( "HIT", false ); // show the result
		}
		else // nothing there
		{
			sound_miss(); // splash
			announce( "MISS", false ); // show the result
		}
	}

	return; // done
}

void state_p1_turn ( void ) // player 1 takes a shot
{
	turn_step( PLAYER_A ); // run the turn for player 1
	// done
	return;
}

void state_p2_turn ( void ) // player 2 takes a shot
{
	turn_step( PLAYER_B ); // run the turn for player 2
	// done
	return;
}

void state_result ( void ) // game over
{

	if ( state_fresh ) // first update after entering
	{
		state_fresh = false; // only once per entry

		announce( winner == PLAYER_A ? "P1 WINS" : "P2 WINS", true ); // declare the winner until someone presses PC10
		sound_win(); // victory fanfare
	}

	if ( button_pressed() ) // PC10 goes back to the title screen
		state_done = true; // leave the game over state

	// done
	return;
}
