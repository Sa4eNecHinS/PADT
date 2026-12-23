# Source from .zshrc in tmux. Only the hook name and pane ID leave the shell.
[[ -o interactive && -n ${TMUX_PANE-} ]] || return 0
zmodload zsh/net/socket || return 0
autoload -Uz add-zsh-hook

_padt_notify() {
    emulate -L zsh
    local sock=/tmp/padt-tmux-${UID}.sock REPLY fd
    [[ -S $sock && ${TMUX_PANE-} == %<-> ]] || return 0
    zsocket "$sock" 2>/dev/null || return 0
    fd=$REPLY
    print -r -u "$fd" -- "$1 $TMUX_PANE" 2>/dev/null
    exec {fd}>&-
    return 0
}

_padt_preexec() { _padt_notify preexec }
_padt_precmd()  { _padt_notify precmd }
_padt_chpwd()   { _padt_notify chpwd }

add-zsh-hook preexec _padt_preexec
add-zsh-hook precmd _padt_precmd
add-zsh-hook chpwd _padt_chpwd
