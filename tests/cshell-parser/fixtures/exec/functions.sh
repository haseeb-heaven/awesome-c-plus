greet() {
    echo "hi, $1 and ${2:-nobody}"
}
upper() {
    tr a-z A-Z
}
insub() (
    echo "subshell start"
    echo "subshell end"
)
greet alice bob
echo pipeline | upper
insub
{
    echo group1
    echo group2
} | upper
