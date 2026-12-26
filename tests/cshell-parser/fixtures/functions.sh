usage() {
    echo "usage: $0 [-v] file..." >&2
}

log() {
    printf '[%s] %s\n' "$(date +%H:%M)" "$*"
}

in_subshell() (
    cd /tmp || exit 1
    pwd
)

with_redirects() {
    echo out
    echo err >&2
} > stdout.log 2> stderr.log

grouped() {
    {
        echo first
        echo second
    } | tr a-z A-Z
}

log "start"
usage 2>/dev/null || true
with_redirects
grouped
