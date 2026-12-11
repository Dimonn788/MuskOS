# MuskOS shell setup
export EDITOR=vi PAGER=less LANG=C.UTF-8
export PS1='\[\e[1;36m\]\u\[\e[0m\]@\[\e[1;32m\]\h\[\e[0m\]:\[\e[1;34m\]\w\[\e[0m\]\$ '
alias ls='ls --color=auto -F'
alias ll='ls -lah'
alias la='ls -A'
alias grep='grep --color=auto'
alias ..='cd ..'
alias ...='cd ../..'
alias df='df -h'
alias free='free -m'
alias cls='clear'
alias update='apk update && apk upgrade'
alias install='apk add'
alias search='apk search'
alias remove='apk del'

# ash's builtin 'help' only lists shell keywords; use the MuskOS cheat-sheet instead
help() { /usr/bin/help "$@"; }
