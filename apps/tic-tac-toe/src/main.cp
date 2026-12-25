/* tic-tac-toe — C+ CLI game against a small deterministic opponent.
 *
 * The board is a 3x3 grid numbered 1..9. You are X, the computer is O.
 * Enter a cell number, or `q` to quit. The opponent takes a winning move,
 * blocks yours, or falls back to the first free cell.
 *
 * Builds natively (build.sh) and as a WebAssembly terminal app
 * (web/build-wasm.sh -> web/index.html?app=tic-tac-toe).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

class TicTacToe {
    char board[9];
    int moves;

    TicTacToe(void) {
        for (int i = 0; i < 9; i++) {
            int label = '1' + i;
            this->board[i] = (char)label;
        }
        this->moves = 0;
    }

    void draw(void) {
        printf("\n");
        printf(" %c | %c | %c\n", this->board[0], this->board[1], this->board[2]);
        printf("---+---+---\n");
        printf(" %c | %c | %c\n", this->board[3], this->board[4], this->board[5]);
        printf("---+---+---\n");
        printf(" %c | %c | %c\n", this->board[6], this->board[7], this->board[8]);
        printf("\n");
    }

    int winner(void) {
        static const int lines[8][3] = {
            {0, 1, 2}, {3, 4, 5}, {6, 7, 8},
            {0, 3, 6}, {1, 4, 7}, {2, 5, 8},
            {0, 4, 8}, {2, 4, 6},
        };
        for (int i = 0; i < 8; i++) {
            char a = this->board[lines[i][0]];
            char b = this->board[lines[i][1]];
            char c = this->board[lines[i][2]];
            if (a == b && b == c && (a == 'X' || a == 'O'))
                return a == 'X' ? 1 : 2;
        }
        return this->moves == 9 ? 3 : 0;
    }

    int take(int cell, char mark) {
        if (cell < 0 || cell > 8)
            return 0;
        if (this->board[cell] == 'X' || this->board[cell] == 'O')
            return 0;
        this->board[cell] = mark;
        this->moves++;
        return 1;
    }

    int choose_move(char mark) {
        static const int lines[8][3] = {
            {0, 1, 2}, {3, 4, 5}, {6, 7, 8},
            {0, 3, 6}, {1, 4, 7}, {2, 5, 8},
            {0, 4, 8}, {2, 4, 6},
        };
        for (int i = 0; i < 8; i++) {
            int a = lines[i][0];
            int b = lines[i][1];
            int c = lines[i][2];
            char first = this->board[a];
            char second = this->board[b];
            char third = this->board[c];
            int free_cell = -1;
            int same = 0;
            if (first == mark) same++;
            else if (first != 'X' && first != 'O') free_cell = a;
            if (second == mark) same++;
            else if (second != 'X' && second != 'O') free_cell = b;
            if (third == mark) same++;
            else if (third != 'X' && third != 'O') free_cell = c;
            if (same == 2 && free_cell >= 0)
                return free_cell;
        }
        {
            char opponent = mark == 'O' ? 'X' : 'O';
            for (int i = 0; i < 8; i++) {
                int a = lines[i][0];
                int b = lines[i][1];
                int c = lines[i][2];
                char first = this->board[a];
                char second = this->board[b];
                char third = this->board[c];
                int free_cell = -1;
                int same = 0;
                if (first == opponent) same++;
                else if (first != 'X' && first != 'O') free_cell = a;
                if (second == opponent) same++;
                else if (second != 'X' && second != 'O') free_cell = b;
                if (third == opponent) same++;
                else if (third != 'X' && third != 'O') free_cell = c;
                if (same == 2 && free_cell >= 0)
                    return free_cell;
            }
        }
        for (int i = 0; i < 9; i++)
            if (this->board[i] != 'X' && this->board[i] != 'O')
                return i;
        return -1;
    }
};

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    TicTacToe game = TicTacToe();
    char line[32];

    if (getenv("CPLUS_PROOF") != (char *)0) {
        int moves = 0;
        int winner = 0;
        if (game.take(0, 'X')) moves++;
        if (game.take(3, 'O')) moves++;
        if (game.take(1, 'X')) moves++;
        if (game.take(4, 'O')) moves++;
        if (game.take(2, 'X')) moves++;
        winner = game.winner();
        printf("TIC_TAC_TOE moves=%d winner=%d\n", moves, winner);
        return (moves == 5 && winner == 1) ? 0 : 1;
    }

    printf("C+ CLI tic-tac-toe: you are X, computer is O.\n");
    for (;;) {
        int state;
        game.draw();
        state = game.winner();
        if (state == 1) { printf("You win!\n"); break; }
        if (state == 2) { printf("Computer wins.\n"); break; }
        if (state == 3) { printf("Draw.\n"); break; }
        printf("Your move (1-9, q to quit): ");
        fflush(stdout);
        if (fgets(line, (int)sizeof(line), stdin) == (char *)0)
            break;
        char c = line[0];
        if (c == 'q' || c == 'Q') {
            break;
        }
        if (c < '1' || c > '9') {
            printf("Enter a cell number from 1 to 9.\n");
            continue;
        }
        if (!game.take((int)(c - '1'), 'X')) {
            printf("That cell is already taken.\n");
            continue;
        }
        if (game.winner() == 0) {
            int move = game.choose_move('O');
            if (move >= 0)
                game.take(move, 'O');
        }
    }
    printf("bye\n");
    return 0;
}
