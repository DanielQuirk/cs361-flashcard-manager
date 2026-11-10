/*
 * Flashcard Manager - Milestone #1 (Sprint 1)
 * CS361 course project main program.
 *
 * A terminal flashcard app in C. Users can:
 *   1. Create a named deck              (User story 1: Create Deck)
 *   2. Add front/back flashcards        (User story 2: Add Flashcard)
 *   3. Review cards one at a time       (User story 3: Review Deck)
 *   4. Read help on commands and limits
 *   5. Exit
 *
 * Quality attributes:
 *   Usability   - numbered menu, a one-line description of each option,
 *                 rules shown before typing, explicit next-step hints.
 *   Reliability - every input is read with bounded buffers, overlong text
 *                 is truncated safely, every allocation is checked, all
 *                 memory is freed, and end-of-input (Ctrl+D / Ctrl+Z)
 *                 exits cleanly instead of crashing or looping.
 *   Flexibility - review can move forward (N), backward (P) or quit (Q)
 *                 at any time; menu options can be used in any order.
 *
 * Build:  make            (or: gcc -std=c99 -Wall -Wextra -o flashcards src/flashcards.c)
 * Run:    ./flashcards
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#define IS_TTY(fd) _isatty(fd)
#else
#include <unistd.h>
#define IS_TTY(fd) isatty(fd)
#endif

/* ---- Limits (shown to the user on screen and on the Help page) ---- */
#define DECK_NAME_MAX 30   /* deck name: 1 to 30 characters  */
#define FRONT_MAX     100  /* card front: up to 100 characters */
#define BACK_MAX      200  /* card back:  up to 200 characters */
#define LINE_BUF      512  /* raw input buffer; longer lines are measured and drained */

#define RULE "=================================================="

typedef struct {
    char front[FRONT_MAX + 1];
    char back[BACK_MAX + 1];
} Flashcard;

typedef struct {
    int exists;                 /* 0 until the user creates a deck */
    char name[DECK_NAME_MAX + 1];
    Flashcard *cards;           /* dynamic array, grows as cards are added */
    size_t count;
    size_t capacity;
} Deck;

/* Result codes for screens: keep going, or input ended (EOF). */
enum { SCREEN_OK = 0, SCREEN_EOF = -1 };

/* ------------------------------------------------------------------ */
/* Input helpers                                                       */
/* ------------------------------------------------------------------ */

/*
 * Reads one full line from stdin into buf (size bytes).
 * - Never writes past buf; at most size-1 characters are kept.
 * - If the line is longer than the buffer, the rest is read and
 *   discarded so it cannot spill into the next prompt.
 * - *full_len receives the true length of the line (after trimming
 *   when it fit; untrimmed overflow is counted as-is).
 * - Leading and trailing whitespace is trimmed.
 * Returns 1 on success, 0 on end of input.
 */
static int read_line(char *buf, size_t size, size_t *full_len)
{
    size_t len = 0;
    size_t total = 0;
    int ch;
    int got_any = 0;

    while ((ch = getchar()) != EOF) {
        got_any = 1;
        if (ch == '\n') {
            break;
        }
        if (ch == '\r') {
            continue; /* Windows line endings */
        }
        if (len + 1 < size) {
            buf[len++] = (char)ch;
        }
        total++;
    }
    buf[len] = '\0';

    if (!got_any && ch == EOF) {
        return 0;
    }

    /* Trim trailing whitespace. */
    while (len > 0 && isspace((unsigned char)buf[len - 1])) {
        buf[--len] = '\0';
        if (total > 0) {
            total--;
        }
    }
    /* Trim leading whitespace. */
    {
        size_t start = 0;
        while (buf[start] != '\0' && isspace((unsigned char)buf[start])) {
            start++;
        }
        if (start > 0) {
            memmove(buf, buf + start, len - start + 1);
            len -= start;
            total = (total >= start) ? total - start : 0;
        }
    }

    if (full_len != NULL) {
        *full_len = (total > len) ? total : len;
    }
    return 1;
}

/* Case-insensitive check for the ":back" cancel command. */
static int is_back_command(const char *s)
{
    const char *cmd = ":back";
    while (*s != '\0' && *cmd != '\0') {
        if (tolower((unsigned char)*s) != *cmd) {
            return 0;
        }
        s++;
        cmd++;
    }
    return *s == '\0' && *cmd == '\0';
}

/* Returns the single letter typed (lower case), or 0 if the input was not one letter. */
static int single_letter(const char *s)
{
    if (s[0] != '\0' && s[1] == '\0' && isalpha((unsigned char)s[0])) {
        return tolower((unsigned char)s[0]);
    }
    return 0;
}

/*
 * Copies src into dst (capacity max+1) keeping at most max bytes.
 * Never cuts a multi-byte UTF-8 character in half.
 * Returns 1 if text was cut off.
 */
static int bounded_copy(char *dst, const char *src, size_t max)
{
    size_t len = strlen(src);
    int truncated = 0;

    if (len > max) {
        len = max;
        truncated = 1;
        /* Back up to the start of a UTF-8 character if needed. */
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) {
            len--;
        }
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
    return truncated;
}

/* Waits for Enter. Returns SCREEN_EOF if input ended. */
static int press_enter(const char *message)
{
    char buf[LINE_BUF];
    printf("\n %s", message);
    fflush(stdout);
    return read_line(buf, sizeof buf, NULL) ? SCREEN_OK : SCREEN_EOF;
}

/* ------------------------------------------------------------------ */
/* Display helpers                                                     */
/* ------------------------------------------------------------------ */

static void clear_screen(void)
{
    /* Only clear a real terminal, so piped/test output stays readable. */
    if (!IS_TTY(1)) {
        printf("\n");
        return;
    }
#ifdef _WIN32
    system("cls");
#else
    printf("\033[2J\033[H");
    fflush(stdout);
#endif
}

static void print_header(const char *title)
{
    printf("%s\n %s\n%s\n", RULE, title, RULE);
}

/* Writes "1 card" or "N cards" into out. */
static void card_count_text(size_t n, char *out, size_t out_size)
{
    snprintf(out, out_size, "%lu %s", (unsigned long)n, n == 1 ? "card" : "cards");
}

/* ------------------------------------------------------------------ */
/* Deck helpers                                                        */
/* ------------------------------------------------------------------ */

static void deck_free(Deck *deck)
{
    free(deck->cards);
    deck->cards = NULL;
    deck->count = 0;
    deck->capacity = 0;
}

/* Adds a card. Returns 1 on success, 0 if memory could not be allocated. */
static int deck_add_card(Deck *deck, const char *front, const char *back)
{
    if (deck->count == deck->capacity) {
        size_t new_cap = (deck->capacity == 0) ? 8 : deck->capacity * 2;
        Flashcard *grown;

        if (new_cap < deck->capacity || new_cap > ((size_t)-1) / sizeof(Flashcard)) {
            return 0; /* size overflow guard */
        }
        grown = (Flashcard *)realloc(deck->cards, new_cap * sizeof(Flashcard));
        if (grown == NULL) {
            return 0; /* old array is still valid; nothing is lost */
        }
        deck->cards = grown;
        deck->capacity = new_cap;
    }
    bounded_copy(deck->cards[deck->count].front, front, FRONT_MAX);
    bounded_copy(deck->cards[deck->count].back, back, BACK_MAX);
    deck->count++;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Screen: Main Menu                                                   */
/* ------------------------------------------------------------------ */

static void show_main_menu(const Deck *deck)
{
    char count[32];

    clear_screen();
    print_header("FLASHCARD MANAGER - MAIN MENU");

    if (!deck->exists) {
        printf(" Active deck: None yet\n");
        printf(" Next step: Choose 1 to create your first deck.\n");
    } else {
        card_count_text(deck->count, count, sizeof count);
        printf(" Active deck: %s (%s)\n", deck->name, count);
        if (deck->count == 0) {
            printf(" Next step: Choose 2 to add your first card.\n");
        } else {
            printf(" Next step: Choose 3 to review, or 2 to add more.\n");
        }
    }

    printf("\n");
    printf(" 1. Create New Deck\n");
    printf("    Make a named deck for one topic.\n");
    printf(" 2. Add Flashcard\n");
    printf("    Add a question and answer to your deck.\n");
    printf(" 3. Start Review\n");
    printf("    Quiz yourself on the deck, one card at a time.\n");
    printf(" 4. Help\n");
    printf("    See the commands and limits.\n");
    printf(" 5. Exit Program\n");
    printf("    Close the app. Decks are NOT saved yet.\n");
}

/* ------------------------------------------------------------------ */
/* Screen: Create Deck  (User story 1)                                 */
/* ------------------------------------------------------------------ */

static int screen_create_deck(Deck *deck)
{
    char input[LINE_BUF];
    char count[32];
    size_t len;

    clear_screen();
    print_header("CREATE NEW DECK");
    printf(" Why: A deck groups cards by topic, like\n");
    printf(" \"CS361 Midterm\" or \"CS361 Sprint 1\".\n\n");
    printf(" Name rules: 1 to %d characters.\n", DECK_NAME_MAX);
    if (deck->exists) {
        card_count_text(deck->count, count, sizeof count);
        printf(" Warning: This replaces your current deck,\n");
        printf(" '%s' (%s). Type :back to keep it.\n", deck->name, count);
    }
    printf(" Type :back and press Enter to cancel.\n");

    for (;;) {
        printf("\n Enter deck name: ");
        fflush(stdout);
        if (!read_line(input, sizeof input, &len)) {
            return SCREEN_EOF;
        }

        if (is_back_command(input)) {
            printf("\n Deck creation canceled. Nothing was created.\n");
            if (deck->exists) {
                card_count_text(deck->count, count, sizeof count);
                printf(" Your deck '%s' was kept, with %s.\n", deck->name, count);
            }
            return press_enter("Press Enter to return to the Main Menu.");
        }

        if (len == 0 || len > DECK_NAME_MAX) {
            printf(" Error: Deck name must be between 1 and %d characters.\n", DECK_NAME_MAX);
            printf(" Nothing was created. Try again, or type :back.\n");
            continue;
        }

        /* Valid name: replace any existing deck with a new empty one. */
        if (deck->exists) {
            card_count_text(deck->count, count, sizeof count);
            printf("\n Your previous deck '%s' (%s) was replaced.", deck->name, count);
        }
        deck_free(deck);
        bounded_copy(deck->name, input, DECK_NAME_MAX);
        deck->exists = 1;

        printf("\n Deck '%s' created successfully.\n", deck->name);
        printf(" It is now your active deck, with 0 cards.\n");
        return press_enter("Press Enter to return to the Main Menu.");
    }
}

/* ------------------------------------------------------------------ */
/* Screen: Add Flashcard  (User story 2)                               */
/* ------------------------------------------------------------------ */

/*
 * Prompts for one side of a card until it is non-empty or :back.
 * Returns 1 = got text, 0 = user typed :back, SCREEN_EOF = input ended.
 */
static int prompt_card_side(const char *step_label, const char *side_name,
                            size_t max, char *out, size_t out_size)
{
    char input[LINE_BUF];
    size_t len;

    for (;;) {
        printf("\n %s\n > ", step_label);
        fflush(stdout);
        if (!read_line(input, sizeof input, &len)) {
            return SCREEN_EOF;
        }
        if (is_back_command(input)) {
            return 0;
        }
        if (len == 0) {
            printf(" Error: The %s cannot be empty. Try again,\n", side_name);
            printf(" or type :back to cancel.\n");
            continue;
        }
        if (bounded_copy(out, input, (max < out_size - 1) ? max : out_size - 1)) {
            printf(" Note: That was longer than %lu characters, so the extra\n", (unsigned long)max);
            printf(" text was cut off. Kept: \"%s\"\n", out);
        }
        return 1;
    }
}

static int screen_add_flashcard(Deck *deck)
{
    char title[80];
    char front[FRONT_MAX + 1];
    char back[BACK_MAX + 1];
    char count[32];
    int r;

    clear_screen();

    if (!deck->exists) {
        print_header("ADD FLASHCARD");
        printf(" Error: There is no deck yet.\n\n");
        printf(" A card needs a deck. To fix this, press Enter,\n");
        printf(" then choose 1 on the Main Menu (Create New Deck).\n\n");
        printf(" Nothing was changed.\n");
        return press_enter("Press Enter to return to the Main Menu.");
    }

    snprintf(title, sizeof title, "ADD FLASHCARD to '%s'", deck->name);
    print_header(title);
    printf(" Why: Cards you add are what you will review.\n");
    printf(" Limits: front %d characters, back %d.\n", FRONT_MAX, BACK_MAX);
    printf(" Extra characters are cut off.\n");
    printf(" Type :back and press Enter to cancel.\n");

    r = prompt_card_side("Step 1 of 2, Front (question or prompt):", "front",
                         FRONT_MAX, front, sizeof front);
    if (r == SCREEN_EOF) {
        return SCREEN_EOF;
    }
    if (r == 1) {
        r = prompt_card_side("Step 2 of 2, Back (answer):", "back",
                             BACK_MAX, back, sizeof back);
        if (r == SCREEN_EOF) {
            return SCREEN_EOF;
        }
    }

    if (r == 0) {
        card_count_text(deck->count, count, sizeof count);
        printf("\n Card creation canceled. No card was saved.\n");
        printf(" Deck '%s' still has %s.\n", deck->name, count);
        return press_enter("Press Enter to return to the Main Menu.");
    }

    if (!deck_add_card(deck, front, back)) {
        printf("\n Error: Not enough memory to save this card.\n");
        printf(" Nothing was changed. Your other cards are safe.\n");
        return press_enter("Press Enter to return to the Main Menu.");
    }

    printf("\n Card saved. Total cards in deck: %lu.\n", (unsigned long)deck->count);
    return press_enter("Press Enter to return to the Main Menu.");
}

/* ------------------------------------------------------------------ */
/* Screen: Review  (User story 3)                                      */
/* ------------------------------------------------------------------ */

static void review_header(const Deck *deck)
{
    char title[80];
    clear_screen();
    snprintf(title, sizeof title, "REVIEW: %s", deck->name);
    print_header(title);
}

static int screen_review(const Deck *deck)
{
    char input[LINE_BUF];
    size_t i = 0;
    size_t total;

    if (!deck->exists || deck->count == 0) {
        clear_screen();
        print_header("REVIEW");
        printf(" Error: There are no cards to review yet.\n\n");
        printf(" To fix this, press Enter, then:\n");
        printf("   1. Choose 1 to create a deck, if you have none.\n");
        printf("   2. Choose 2 to add at least one card.\n");
        printf("   3. Choose 3 to start the review.\n\n");
        printf(" Nothing was changed.\n");
        return press_enter("Press Enter to return to the Main Menu.");
    }

    total = deck->count;

    for (;;) {
        const Flashcard *card = &deck->cards[i];
        int is_first = (i == 0);
        int is_last = (i == total - 1);
        int letter;

        /* --- State 1: card prompt --- */
        review_header(deck);
        printf(" Why: Review shows what you remember. It never\n");
        printf(" changes or deletes your cards.\n\n");
        printf(" Card %lu of %lu: %s\n\n", (unsigned long)(i + 1), (unsigned long)total, card->front);
        printf(" Press Enter to reveal the answer.\n");
        printf(" Or type Q and press Enter to quit to the Menu.\n\n > ");
        fflush(stdout);
        if (!read_line(input, sizeof input, NULL)) {
            return SCREEN_EOF;
        }
        if (single_letter(input) == 'q') {
            return SCREEN_OK;
        }
        /* Enter (or any other text, such as a typed guess) reveals the answer. */

        /* --- State 2: answer revealed --- */
        review_header(deck);
        printf(" Card %lu of %lu: %s\n", (unsigned long)(i + 1), (unsigned long)total, card->front);
        printf(" Answer: %s\n\n", card->back);

        if (is_first && is_last) {
            printf(" This is the only card. Press Q to quit to the Main Menu,\n");
            printf(" then choose 2 to add more cards.\n\n");
            printf(" [Q] Quit to Menu\n");
        } else if (is_first) {
            printf(" This is the first card. Press N for the next card,\n");
            printf(" or Q to quit to the Main Menu.\n\n");
            printf(" [N] Next Card | [Q] Quit to Menu\n");
        } else if (is_last) {
            printf(" This is the last card. Press P to go back,\n");
            printf(" or Q to quit to the Main Menu.\n\n");
            printf(" [P] Previous Card | [Q] Quit to Menu\n");
        } else {
            printf(" Type N to move on, P to go back, or Q to quit.\n");
            printf(" [N] Next Card | [P] Previous Card | [Q] Quit to Menu\n");
        }

        for (;;) {
            if (is_first && is_last) {
                printf("\n Type Q and press Enter: ");
            } else if (is_first) {
                printf("\n Type N or Q and press Enter: ");
            } else if (is_last) {
                printf("\n Type P or Q and press Enter: ");
            } else {
                printf("\n Type N, P or Q and press Enter: ");
            }
            fflush(stdout);

            if (!read_line(input, sizeof input, NULL)) {
                return SCREEN_EOF;
            }
            letter = single_letter(input);

            if (letter == 'q') {
                return SCREEN_OK;
            }
            if (letter == 'n') {
                if (is_last) {
                    printf(" There is no next card. This is the last card.\n");
                    continue;
                }
                i++;
                break;
            }
            if (letter == 'p') {
                if (is_first) {
                    printf(" There is no previous card. This is the first card.\n");
                    continue;
                }
                i--;
                break;
            }
            printf(" Invalid choice. Please use one of the letters shown.\n");
        }
    }
}

/* ------------------------------------------------------------------ */
/* Screen: Help                                                        */
/* ------------------------------------------------------------------ */

static int screen_help(void)
{
    clear_screen();
    print_header("HELP: COMMANDS AND LIMITS");
    printf(" Main Menu   Type a number from 1 to 5, then Enter.\n");
    printf(" Create Deck Type a name, 1 to %d characters.\n", DECK_NAME_MAX);
    printf(" Add Card    Type the front, then the back.\n");
    printf(" Review      Enter reveals the answer.\n");
    printf("             N next card, P previous, Q quit.\n");
    printf(" Cancel      Type :back at any Create Deck or\n");
    printf("             Add Flashcard prompt.\n");
    printf(" Letters     N, P, and Q work in upper or lower case.\n\n");
    printf(" Limits      Card front: %d characters.\n", FRONT_MAX);
    printf("             Card back: %d characters.\n", BACK_MAX);
    printf("             Longer text is cut off.\n");
    printf(" Saving      Decks are kept in memory only. When you\n");
    printf("             exit, all decks and cards are erased.\n");
    return press_enter("Press Enter to return to the Main Menu.");
}

/* ------------------------------------------------------------------ */
/* Exit                                                                */
/* ------------------------------------------------------------------ */

static void say_goodbye(const Deck *deck)
{
    char count[32];

    if (deck->exists) {
        card_count_text(deck->count, count, sizeof count);
        printf("\n Goodbye! 1 deck (%s) was erased.\n", count);
    } else {
        printf("\n Goodbye! You had no deck, so nothing was erased.\n");
    }
    printf(" Thank you for studying with Flashcard Manager.\n\n");
}

/* ------------------------------------------------------------------ */
/* Main loop                                                           */
/* ------------------------------------------------------------------ */

int main(void)
{
    Deck deck;
    char input[LINE_BUF];
    int redraw = 1;
    int result = SCREEN_OK;

    memset(&deck, 0, sizeof deck);

    for (;;) {
        if (redraw) {
            show_main_menu(&deck);
        }
        printf("\n Enter a number (1-5) and press Enter: ");
        fflush(stdout);

        if (!read_line(input, sizeof input, NULL)) {
            break; /* input ended: exit cleanly */
        }

        redraw = 1;
        if (strcmp(input, "1") == 0) {
            result = screen_create_deck(&deck);
        } else if (strcmp(input, "2") == 0) {
            result = screen_add_flashcard(&deck);
        } else if (strcmp(input, "3") == 0) {
            result = screen_review(&deck);
        } else if (strcmp(input, "4") == 0) {
            result = screen_help();
        } else if (strcmp(input, "5") == 0) {
            break;
        } else {
            printf(" Invalid choice. Please enter a number from 1 to 5.\n");
            redraw = 0;
            continue;
        }

        if (result == SCREEN_EOF) {
            break;
        }
    }

    say_goodbye(&deck);
    deck_free(&deck);
    return 0;
}
