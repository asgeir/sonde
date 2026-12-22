#!/bin/sh
# What runs in the tour run's terminal (design 0076): it keeps each line typed there, for
# run.py to pass on. run.py types "[sent]" at the end of the user's turn; the lines are
# then complete, and the terminal is cleared, as Claude Code's is when a message is sent.
typed=/home/app/typed.txt
: > "$typed"
clear_terminal() {
    printf '\033[H\033[2J(the terminal you type to your agent in)\n'
}
clear_terminal
while IFS= read -r line; do
    if [ "$line" = "[sent]" ]; then
        mv "$typed" "$typed.sent"
        : > "$typed"
        clear_terminal
    else
        printf '%s\n' "$line" >> "$typed"
    fi
done
