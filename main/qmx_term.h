#pragma once
/* A terminal session with the radio's own menus.
 *
 * QDX (2026-12-30): it has the same kind of menus, but one serial port, so the
 * session borrows the CAT port - cat_term_borrow() in cat.h. The rest of this
 * comment is about the QMX, on its SECOND serial port.
 *
 * WHY PORT 2. The QMX manual is explicit that closing a terminal session without
 * choosing "Exit terminal" leaves the radio refusing CAT commands. On the shared
 * port that would kill the panadapter. Measured 2026-08-16: with "USB serial
 * ports" set to 2 the radio's second CDC function starts at INTERFACE 5, our USB
 * host opens it, and CAT on interface 0 stays usable. So a session here cannot
 * take the panadapter down even if it ends badly. The Tab5 still PAUSES its
 * polling for the session: SSB Calibration does not run with it (qmx_term.c).
 *
 * The extra port is off by default and is itself settable over CAT
 * (System config|GPS & Ser. ports|USB serial ports), which is what makes this
 * usable on a HEADLESS QMX+ - otherwise enabling the port would require the menu
 * that the terminal exists to reach.
 */
#include <stdbool.h>
#include "util/ansi_term.h"

/* Open port 2 and enter terminal mode (the radio switches on a bare CR).
 * Returns false if the port is not there - almost always because the radio is
 * still set to one serial port. */
bool qmx_term_open(void);

/* Leave terminal mode PROPERLY and close the port. Safe to call when not open.
 *
 * This drives the radio's own "Exit terminal" menu item rather than just
 * dropping the connection, because dropping it is precisely what the manual
 * warns against. It reads the screen to find the item instead of sending a
 * fixed number of cursor keys, so it still works if the menu changes.
 *
 * There is NO idle timeout (removed 2026-12-16 at the operator's demand: it cut
 * off tests in progress). A session ends only on close or disconnect, so a
 * browser that vanishes leaves the radio in its menus until someone opens Radio
 * menus again and closes it. */
void qmx_term_close(void);

bool qmx_term_is_open(void);

/* Why the last qmx_term_open() failed, in words for the operator, or NULL when
 * the reason is the QMX's second serial port. */
const char *qmx_term_open_error(void);

/* For cat.c at link-up, when the radio does not say what it is: look for a live
 * menu on the CAT port and walk the radio out of it. True when it was in its
 * menus and is out now. Takes about 1.5 s when there is no menu. */
bool qmx_term_rescue(void);

/* True when the last session's close could not confirm that the radio left
 * its menus. A radio left there need not answer CAT, so the IQ check fails and
 * the IQ banner says so instead of blaming the IQ Mode setting. */
bool qmx_term_left_in_menus(void);

/* Send a keystroke. Names: "up", "down", "left", "right", "enter", "esc",
 * "ctrl-q", "bksp" (sends 0x7F - see below), or a single printable character.
 *
 * The delete key sends 0x7F, MEASURED on the radio - not 0x08.
 *
 * Randy N4OPI answered the open question from PuTTY ("Backspace deletes leftward,
 * Del does nothing"), and I read "Backspace" as 0x08. PuTTY's Backspace sends
 * 0x7F by default, so his Backspace WAS 0x7F. Measured on 1_04_004 in
 * Protection -> Max. PA voltage, with up/down as the control: 0x08, left, right
 * and Enter do NOTHING; 0x7F deletes leftward and typing then appends.
 *
 * The key is still NAMED "bksp" and labelled BS, because backspace is what it does
 * to the operator - only the byte changed.
 *
 * ⚠ The model is backspace-and-retype, not arrow-adjust, and the arrows moving
 * between columns in a TABLE is correct behaviour - do not "fix" that. */
/* Send one key. No key is refused, including those that transmit (the sweeps,
 * SSB Calibration, `t`/`p` on Diagnostics): the operator had the T65 refusal
 * removed 2026-12-16.
 *
 * err/err_len: optional, cleared. Returns false when there is no session. */
bool qmx_term_key_checked(const char *name, char *err, size_t err_len);

/* A click on the 80x24 screen at row/col. On a menu line it moves the highlight
 * there, key by key with the screen read in between, and presses Enter. On a
 * setting it selects the value; on "Ctrl-Q: Quit" it goes back. A line that
 * transmits or resets needs a second click. `seen` is qmx_term_row_hash() of
 * the row as the user saw it: if the radio has drawn something else there
 * since, the click does nothing.
 *
 * Returns true when the click was used or had nothing to do. False with words
 * in err when the user must know something, false without words when there is no
 * session. Blocks up to some seconds: never call it from the LVGL task. */
bool qmx_term_click(int row, int col, uint32_t seen, char *err, size_t err_len);
uint32_t qmx_term_row_hash(const char *text);

/* Walk to a menu item by its TEXT and select it.
 *
 * Screen-driven, exactly like the exit walk: find the row containing `label`,
 * step ONE key at a time toward the reverse-video selection, re-read, and
 * press Enter when they meet. A fixed key count would break the moment a menu
 * gains an item or the radio starts somewhere else.
 *
 * ⛔ IT PRESSES ENTER. Only ever call it with a label you are certain of:
 * "Hardware tests" is a submenu, but its siblings include SWR sweep, LPF sweep
 * and PA mod. test, which KEY THE TRANSMITTER. The walk uses arrows alone
 * until the selection is on the named row, so a label that is not on screen
 * returns false without pressing anything.
 *
 * Blocks for up to a couple of seconds. Call it from a worker task, never from
 * the LVGL task. */
bool qmx_term_select(const char *label);

/* Borrow the screen for reading. Returns NULL when no session is open (or the
 * lock could not be had), otherwise a pointer that stays valid until the
 * matching unlock - which the caller MUST make, promptly, because the USB RX
 * callback blocks on the same lock while it is held.
 *
 * Read it in place rather than copying: ansi_term_t is ~4 KB, and a local that
 * size is a stack-protection fault on most tasks on this board. `dirty_seq`
 * lets a UI skip a redraw when nothing has changed. */
const ansi_term_t *qmx_term_lock_screen(void);
void qmx_term_unlock_screen(void);
