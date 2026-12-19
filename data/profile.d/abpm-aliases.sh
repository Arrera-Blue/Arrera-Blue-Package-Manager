# Sur Arrera Blue OS, abpm est le seul à gérer les paquets : dnf et flatpak sont bloqués dans le terminal.
# Pour forcer en cas de besoin : /usr/bin/dnf et /usr/bin/flatpak (les scripts ne sont pas concernés)

_abpm_blocked() {
    printf '\033[1;33m[Arrera Blue OS]\033[0m %s est géré par abpm. Utilisez : \033[1;32mabpm\033[0m (ou /usr/bin/%s pour forcer)\n' "$1" "$1" >&2
    return 1
}

# Un alias ne s'applique pas au mot qui suit sudo : il faut vérifier la commande ici
_abpm_sudo() {
    case "$1" in
        dnf|flatpak) _abpm_blocked "$1" ;;
        *) command sudo "$@" ;;
    esac
}

alias dnf='_abpm_blocked dnf'
alias flatpak='_abpm_blocked flatpak'
alias sudo='_abpm_sudo'
