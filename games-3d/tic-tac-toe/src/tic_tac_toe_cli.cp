/* C+ CLI game: tic-tac-toe against a small deterministic opponent.
 *
 * The board is a 3x3 grid numbered 1..9. You are X, the computer is O.
 * Enter a cell number, or `q` to quit. The opponent takes a winning move,
 * blocks yours, or falls back to the first free cell.
 *
 * Build & run (from repo root):
 *   ./build/c+ examples/apps/games/tic_tac_toe_cli.cp -o /tmp/cplus-ttt
 *   printf "5\n1\n9\nq\n" | /tmp/cplus-ttt
 */
#include <stdlib.h>
#include "stdlib/io.hp"
#include "stdlib/string.hp"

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
        println("");
        println(" {} | {} | {}", this->board[0], this->board[1], this->board[2]);
        println("---+---+---");
        println(" {} | {} | {}", this->board[3], this->board[4], this->board[5]);
        println("---+---+---");
        println(" {} | {} | {}", this->board[6], this->board[7], this->board[8]);
        println("");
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

int main(void) {
    TicTacToe game = TicTacToe();
    char line[32];
    error err = error();

    if (getenv("CPLUS_PROOF") != (char *)0) {
        int moves = 0;
        int winner = 0;
        if (game.take(0, 'X')) moves++;
        if (game.take(3, 'O')) moves++;
        if (game.take(1, 'X')) moves++;
        if (game.take(4, 'O')) moves++;
        if (game.take(2, 'X')) moves++;
        winner = game.winner();
        print("TIC_TAC_TOE moves=", moves, " winner=", winner);
        return (moves == 5 && winner == 1) ? 0 : 1;
    }

    println("C+ CLI tic-tac-toe: you are X, computer is O.");
    for (;;) {
        int state;
        game.draw();
        state = game.winner();
        if (state == 1) {
            println("You win!");
            break;
        }
        if (state == 2) {
            println("Computer wins.");
            break;
        }
        if (state == 3) {
            println("Draw.");
            break;
        }
        print("Your move (1-9, q to quit): ");
        if (read_line(line, sizeof(line), &err) != STDLIB_OK)
            break;
        string text = string(line);
        text.trim();
        if (text.equals("q") || text.equals("quit")) {
            text.drop();
            break;
        }
        if (text.len() != 1u || text.at(0u) < '1' || text.at(0u) > '9') {
            println("Enter a cell number from 1 to 9.");
            text.drop();
            continue;
        }
        if (!game.take((int)(text.at(0u) - '1'), 'X')) {
            println("That cell is already taken.");
            text.drop();
            continue;
        }
        text.drop();
        if (game.winner() == 0) {
            int move = game.choose_move('O');
            if (move >= 0)
                game.take(move, 'O');
        }
    }
    println("bye");
    return 0;
}
