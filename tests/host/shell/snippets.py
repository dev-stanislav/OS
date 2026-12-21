"""Shell scripts run by MiniOS sh and by dash: output and exit status must agree."""

SAME = r'''
echo hello world
---
echo "a  b" 'c  d' e\ f a"b"'c'd
---
echo "a\$b \"q\" \\ \x" "`echo hi`" | cat
---
echo one; echo two;echo three
---
x=5; echo $x "$x" '$x' ${x}y "${x}z"
---
x="a  b   c"; echo $x; echo "$x"; set -- $x; echo $#
---
IFS=:; x="a:b::c:"; set -- $x; echo $#; for i in $x; do echo "[$i]"; done
---
IFS=" :"; x=" a : b:c  d :"; set -- $x; echo $#; for i in "$@"; do echo "[$i]"; done
---
IFS=; x="a b"; set -- $x; echo $#
---
unset IFS; x="a	b
c"; set -- $x; echo $#
---
echo ${u-default} ${u:-default2} "${u:-a b}" ${u:-a b}; set -- ${u:-a b}; echo $#
---
x=; echo "[${x-d}]" "[${x:-d}]" "[${x+s}]" "[${x:+s}]" "[${u+s}]"
---
echo ${u:=assigned}; echo $u; echo ${u:=other}
---
(echo ${u:?custom message}; echo no) 2>/dev/null; echo $?
---
(echo ${u?}; echo no) 2>/dev/null; echo $?
---
x=/usr/local/lib/libfoo.so.1; echo ${x#*/} ${x##*/} ${x%/*} ${x%%/*} ${x%.*} ${x%%.*} ${#x}
---
x='a*b*c'; echo "${x#*'*'}" "${x%"*"*}" "${x##*\*}"
---
p='*'; x=abc; echo "${x#$p}" "${x#"$p"}" "${x##$p}"
---
x="hello world"; echo "${x%% *}" "${x#* }"
---
echo "${x:-"quoted inner"}" "${x:-'single'}" ${x:-'single quoted'}
---
echo "${x:-$(echo sub)}" "${x:-`echo back`}" "${x:-${y:-nested}}"
---
echo ${#} ${#*} $#; set -- a b c; echo ${#} $#
---
set -- "a b" c ""; for i in "$@"; do echo "[$i]"; done; for i in $@; do echo "<$i>"; done; echo "$*"; IFS=-; echo "$*"
---
set --; for i in "$@"; do echo no; done; echo "x$@y"; set -- ""; echo $#; set -- "$@"; echo $#
---
set -- a b; echo "x$@y" x"$*"y; echo "$@$@"
---
set -- 1 2 3 4 5 6 7 8 9 ten eleven; echo ${10} ${11} $1
---
set -- a b c d; shift; echo $1 $#; shift 2; echo $@
---
echo $(echo a; echo b) "$(echo a; echo b)"; x=$(printf 'a\n\n\n'); echo "[$x]"
---
echo $(echo $(echo $(echo deep)))
---
echo "$(echo "a b" | tr a-z A-Z)" "$(echo ")")" $(case x in x) echo yes;; esac)
---
echo `echo \`echo nested\``; echo "`echo "quoted"`"
---
x=$(exit 3); echo $?; x=$(exit 4) y=$(true); echo $?; false; x=1; echo $?
---
echo $((1+2*3)) $(( (1+2)*3 )) $((10/3)) $((10%3)) $((-7/2)) $((-7%2)) $((1<<10)) $((255>>4))
---
echo $((5>3)) $((5<3)) $((5==5)) $((5!=5)) $((1&&0)) $((1||0)) $((!5)) $((~5)) $((5&3)) $((5|3)) $((5^3))
---
echo $((1?2:3)) $((0?2:3)) $((1?0?4:5:6)) $((0x1f)) $((010)) $((  7  ))
---
x=5; echo $((x+1)) $(($x*2)) $((x+=3)) $x $((x=2)) $x
---
x=5; echo $((x*x)); echo $((${x}2)); echo "$((x
+1))"
---
echo $((1/0)) 2>/dev/null; echo not reached
---
i=0; while [ $i -lt 5 ]; do i=$((i+1)); [ $i = 2 ] && continue; [ $i = 4 ] && break; echo $i; done; echo end $i
---
i=0; until [ $i -ge 3 ]; do echo $i; i=$((i+1)); done
---
for i in 1 2 3; do for j in a b c; do [ $j = b ] && continue 2; echo $i$j; done; done
---
for i in 1 2 3; do for j in a b c; do [ $i$j = 2b ] && break 2; echo $i$j; done; done; echo $i $j
---
for i in; do echo no; done; echo $?; for x in a b
do echo $x; done
---
set -- p q; for a do echo $a; done; for a
do echo $a; done
---
if true; then echo yes; else echo no; fi; if false; then echo yes; elif true; then echo elif; else echo no; fi
---
if false; then echo x; fi; echo $?; while false; do :; done; echo $?
---
case abc in a*) echo 1;; *) echo 2;; esac; case abc in x|abc) echo 1;; esac; case x in y) ;; esac; echo $?
---
case "a b" in "a b") echo quoted;; esac; case '*' in '*') echo star;; esac; case abc in '*') echo no;; esac
---
case a in [!a]) echo no;; [a-c]) echo range;; esac; case - in [a-]) echo dash;; esac; case ] in []]) echo br;; esac
---
x='a*'; case abc in $x) echo match;; esac; case abc in "$x") echo no;; *) echo literal;; esac
---
case x in (x) echo paren;; esac; case '' in '') echo empty;; esac; case a/b in *) echo slash;; esac; case a/b in a?b) echo q;; esac
---
f() { echo "f: $1 $#"; return 7; }; f a b; echo $?; f; echo $?
---
f() { local x=inner; echo $x; g; }; g() { echo "g sees $x"; }; x=outer; f; echo $x
---
f() { x=changed; }; x=1; f; echo $x; f() { echo redefined; }; f
---
f() { [ $1 -le 1 ] && { echo 1; return; }; echo $(( $1 * $(f $(($1-1))) )); }; f 6
---
f() ( exit 3 ); f; echo $?; f() { set -- x y; echo $#; }; set -- 1; f; echo $#
---
f() { return; }; false; f; echo $?; f() { false; return; }; f; echo $?
---
f() { for i; do echo "<$i>"; done; }; f "a b" c
---
true && echo a || echo b; false && echo a || echo b; false || false; echo $?; true && false; echo $?
---
! true; echo $?; ! false; echo $?; ! false | true; echo $?
---
(echo sub; exit 5); echo $?; x=1; (x=2; echo $x); echo $x; { echo group; x=3; }; echo $x
---
echo a | cat | cat | tr a b; echo a | (read x; echo "got $x"); false | true; echo $?; true | false; echo $?
---
printf 'a\nb\nc\n' | while read l; do echo "<$l>"; done
---
printf '  a  b  c  \n' | (read x y; echo "[$x][$y]"); printf 'a\\ b c\n' | (read x y; echo "[$x][$y]")
---
printf 'a\\\nb\n' | (read x; echo "[$x]"); printf 'a\\nb\n' | (read -r x; printf '%s\n' "$x"); printf 'noeol' | (read x; echo $? $x)
---
echo a:b:c | (IFS=: read x y z; echo "$x-$y-$z"); echo a:b:c: | (IFS=: read x y; echo "$x-$y"); echo a: | (IFS=: read x; echo "$x")
---
printf '' | (read x; echo "$? [$x]")
---
cat <<EOF
x is $x and $(echo sub) and \$escaped and `echo back` $((1+1))
  "quotes" 'stay' \" \n
EOF
---
x=val; cat <<'EOF'
$x stays `here` \$
EOF
---
cat <<-EOF
	tabs removed
		both
	EOF
echo after
---
cat <<A; cat <<B
first
A
second
B
---
cat <<EOF | tr a-z A-Z
piped
EOF
echo done
---
x=$(cat <<EOF
inside )substitution
EOF
); echo "$x"
---
while read a b; do echo "$b $a"; done <<EOF
1 one
2 two
EOF
---
cat <<EOF
line one \
continued
${u:-default}
EOF
---
echo one >f; echo two >>f; cat f; cat <f; echo x 2>/dev/null >&2; cat f f 2>&1 | wc -l | tr -d ' '
---
echo err >&2 2>/dev/null; { echo out; echo err >&2; } 2>f; cat f; { echo o; echo e >&2; } >g 2>&1; cat g
---
exec 3>f; echo to3 >&3; exec 3>&-; cat f; exec 4<f; read x <&4; echo $x; exec 4<&-
---
echo a 3>&1 1>&2 2>&3 | cat; echo hidden >/dev/null; >empty; [ -f empty ] && echo created; cat empty
---
cat <missing 2>/dev/null; echo $?; echo x 2>/dev/null >nodir/file; echo $?; echo next
---
set -C; echo a >f; (echo b >f) 2>/dev/null; echo $?; echo c >|f; cat f
---
nosuchcommand 2>/dev/null; echo $?; ./f 2>/dev/null; echo $?; touch f; ./f 2>/dev/null; echo $?
---
printf '#!/bin/sh\necho script $1\n' >s; chmod +x s; ./s arg; printf 'echo plain $1 $#\n' >t; chmod +x t; ./t arg b
---
touch a1 a2 b1 .h; echo *; echo a*; echo [ab]1; echo ?1; echo z*; echo "a*" 'a'*; echo [!a]*
---
mkdir d d/e; touch d/x d/y d/e/z; echo d/*; echo */x; echo d/*/z; echo */; echo ./d/[xy]
---
touch 'a b' 'c d'; for i in *; do echo "[$i]"; done; set -f; echo *; set +f; x='*'; echo $x "$x"
---
touch a\*b axb; echo a\*b; echo a*b; echo 'a*'b
---
export V=exported; sh -c 'echo $V'; W=temp sh -c 'echo $W'; echo "[$W]"; unset V; sh -c 'echo "[$V]"'
---
x=1; x=2 true; echo $x; x=2 :; echo $x; x=3 y=$x eval 'echo $x $y'
---
readonly r=1; (r=2; echo no) 2>/dev/null; echo $? $r
---
set -e; false || true; if false; then :; fi; ! true; echo ok; false; echo no
---
set -e; f() { false; echo in f; }; f || echo handled; f; echo no
---
set -e; (false; echo no); echo no
---
set -e; x=$(false); echo no
---
set -e; while false; do :; done; true && false || true; echo $(false) ok; false | true; echo end
---
set -u; echo ${x-ok}; (echo $x) 2>/dev/null; echo $?; echo "$@"; echo $x 2>/dev/null; echo no
---
sh -c 'echo $0 $1 $2' zero one two; sh -c 'exit 9'; echo $?; echo 'echo from stdin $#' | sh; echo 'echo $1' | sh -s arg
---
printf 'read x\nthe line\necho "got $x"\n' >s; sh ./s <s
---
trap 'echo bye' EXIT; echo hi; exit 3
---
(trap 'echo sub bye' EXIT; echo in sub); echo after; trap 'echo t' EXIT; (echo x); sh -c 'trap "echo inner \$?" 0; exit 4'; echo $?
---
trap 'echo usr1' USR1; kill -USR1 $$; echo after; trap - USR1; trap '' TERM; kill -TERM $$; echo survived
---
sh -c 'kill -TERM $$'; echo $?; sh -c 'kill -KILL $$' 2>/dev/null; echo $?
---
sleep 0.05 & wait $!; echo $?; (exit 6) & wait $!; echo $?; wait; echo $?; wait 999999; echo $?
---
(sleep 0.05; echo bg) & echo fg; wait; echo end
---
x=1; (sleep 0.1; exit 2) & p=$!; (sleep 0.05; exit 3) & q=$!; wait $p; echo $?; wait $q; echo $?
---
eval 'x=5; echo $x'; eval echo '$x'; eval; echo $?; false; eval ""; echo $?; eval 'exit 4'; echo no
---
echo 'y=sourced; echo $y; return 3; echo no' >s; . ./s; echo $? $y
---
alias foo='echo aliased'
foo bar
unalias foo
foo 2>/dev/null; echo $?
---
alias e='echo ' x=expanded
e x; \e x 2>/dev/null; echo $?
---
command echo hi; command -v echo; command -v nosuch; echo $?; command -v ls >/dev/null; echo $?; f() { :; }; command -v f
---
cd /; pwd; cd /usr/bin; pwd; cd ..; pwd; cd - ; pwd; cd nosuch 2>/dev/null; echo $?
---
mkdir -p d/e; ln -s d/e l; cd l; pwd | sed 's/.*\///'; cd ..; ls | tr '\n' ' '; cd -P l; pwd | sed 's/.*\/d/d/'
---
umask 022; umask; umask 077; umask; touch f; ls -l f | cut -c1-10; umask -S; umask u=rwx,g=rx,o=; umask
---
while getopts ab:c o -a -b val -c rest; do echo "$o $OPTARG"; done; echo $OPTIND $o
---
set -- -xyfile -z end; while getopts xy:z o; do echo "$o $OPTARG"; done; shift $((OPTIND-1)); echo $@
---
while getopts :ab: o -q -b; do echo "$o $OPTARG"; done
---
printf '%s-%s\n' a b c d; printf '%d %5d|%-5d|%05d\n' 1 2 3 4; printf '%x %X %o %c %%\n' 255 255 8 abc; printf 'no newline'
---
printf '%5s|%-5s|%.2s\n' ab cd efgh; printf '%b' 'a\tb\n'; printf 'x\ty\\\n'; printf '%s\n'; printf '%d\n' 0x1f 010 -5
---
printf '%*d|%.*s\n' 5 42 2 abcdef; printf '%.3f %e %g\n' 3.14159 1234.5 0.0001; printf '\101\n'
---
printf '%d\n' abc 2>/dev/null; echo $?; printf '%s %s\n' only; printf '%i\n' "'A"
---
[ a = a ]; echo $?; [ a = b ]; echo $?; [ -z "" ]; echo $?; [ -n "" ]; echo $?; [ ]; echo $?; [ x ]; echo $?
---
[ 1 -lt 2 -a 3 -gt 2 ]; echo $?; [ 1 -lt 2 -o 3 -gt 4 ]; echo $?; [ ! 1 = 2 ]; echo $?; [ \( 1 = 1 \) ]; echo $?
---
[ = = = ]; echo $?; [ ! ]; echo $?; [ -f ]; echo $?; [ "(" = "(" ]; echo $?; test ! -f x; echo $?
---
[ 1 -eq a ] 2>/dev/null; echo $?; [ -d / ]; echo $?; [ -e /nosuch ]; echo $?; [ " 5 " -eq 5 ]; echo $?
---
touch f; mkdir d; ln -s f l; ln -s no dang; for t in -e -f -d -s -L -r; do for x in f d l dang; do test $t $x; printf $?; done; done; echo
---
:; echo $?; true; echo $?; false; echo $?; type nosuch >/dev/null 2>&1; [ $? = 0 ]; echo $?
---
echo a#b # comment
# whole line
echo c; #end
---
echo a \
  b
ec\
ho joined
---
x='a
b'; echo "$x"; echo $x
---
{ echo a; echo b; } | cat; { exit 3; } | cat; echo $?; if true; then echo x; fi | tr x y; for i in 1 2; do echo $i; done > f; cat f
---
echo ~root | grep -c /; echo "~" '~' \~; x=~; [ "$x" = "$HOME" ] && echo home; x=~/a:~/b; [ "$x" = "$HOME/a:$HOME/b" ] && echo both; echo a~
---
HOME=/h; echo ~ ~/x a:~
---
echo "$-" | grep -c e; set -e; echo "$-" | grep -c e; set +e; false; echo alive
---
set -x 2>/dev/null; echo traced 2>/dev/null; { set +x; } 2>/dev/null; echo off
---
x=5; set x y; echo $1; unset x; echo ${x-unset}; unset nosuch; echo $?; set -- -a; echo $1
---
f() { echo func; }; unset -f f; f 2>/dev/null; echo $?
---
if echo 'if true; then echo x' | sh 2>/dev/null; then echo ok; else echo bad; fi; sh -c 'echo "unterminated' 2>/dev/null; echo $?
---
sh -c 'fi' 2>/dev/null; echo $?; sh -c 'echo a; ;' 2>/dev/null; echo $?; sh -c 'case x in' 2>/dev/null; echo $?; sh -c 'a | | b' 2>/dev/null; echo $?
---
eval 'echo (' 2>/dev/null; echo no
---
echo 1; exit; echo 2
---
(exit 257); echo $?; exit 300
---
echo $(( 9223372036854775807 )) $(( 0 - 9223372036854775807 - 1 ))
---
echo '#' a#; echo x;# c
echo "#no"; echo ${x#y} $#
---
x=abc; echo ${x}def "${x}"def $x-def $x.def; echo $x$x "$x$x"; echo "$"  "a$ b" $; echo "a$'b'"
---
x="1 2 3"; for i in $x; do printf "<$i>"; done; echo; for i in "$x"; do printf "<$i>"; done; echo; for i in $x"4 5"; do printf "<$i>"; done; echo
---
x='a b'; y=$x; echo "$y"; y=$x$x; echo "$y"; z="$x"' c'; echo $z; export q=lit; echo $q
---
set -- a 'b c' d; y=$*; echo "$y"; y=$@; echo "$y"; y="$*"; echo "$y"; IFS=,; y=$*; echo "$y"; case $* in a,*) echo comma;; esac
---
seq 1 3 | { while read n; do s=$((s+n)); done; echo $s; }; echo "[$s]"
---
yes | head -n 2; echo $?; echo big | cat - | cat; (exit 1) || echo or; (exit 0) && echo and
---
while :; do echo once; break; done | cat; for i in 1 2 3; do echo $i; done | while read x; do [ $x = 2 ] && break; echo $x; done
---
n=0; while [ $n -lt 2000 ]; do n=$((n+1)); done; echo $n; s=; for i in $(seq 1 300); do s="$s$i"; done; echo ${#s}
---
f() { f2() { echo inner; }; f2; }; f; f2; f() { case $1 in a) echo A;; esac; }; f a; f b; echo $?
---
f() { while read x; do echo "f$x"; done; }; printf '1\n2\n' | f; f <<E
heredoc
E
f() { cat; } <<E
attached
E
f </dev/null; f
---
x=0; f() { x=$((x+1)); }; f; f; echo $x; $(echo echo) computed; c='echo word'; $c; "$c" 2>/dev/null; echo $?
---
"" 2>/dev/null; echo $?; $nothing; echo $?; $nothing echo shifted; x= $nothing; echo "[$x]"
---
> f echo first; <f cat; 2>&1 echo dup; f=1>g; echo "$f"; cat g
---
echo {a,b} a{ } }; { echo x;}; echo if then fi; echo a=b x=1
---
break; continue; echo $?; for i in 1; do (break); echo in; done
---
LC_ALL=C; x=aXbX; echo ${x%X*} ${x%%X*} ${x#*X} ${x##*X}; x=//a//b; echo ${x##*/} ${x%/*}; x=; echo "[${x#a}]"
---
echo "${x+"a b"}" "${HOME:+set}"; x=1; echo "${x+"a b"}" ${x+"c d"} ${x+e f}; set -- ${x+"c d" e}; echo $#
---
cd /tmp && cd . && pwd; cd /usr/./bin/..; pwd
---
times >/dev/null; echo $?; shift 0; echo $?; (shift 5) 2>/dev/null; echo $?
---
f() { local i; for i in 1 2; do g; done; echo "f$i"; }; g() { i=9; }; i=out; f; echo $i
---
x='$(echo no)'; echo "$x" $x; y="$(printf '%s' "$x")"; echo "$y"; eval "echo $x"
---
echo a |
# comment inside
cat; true &&
echo b
---
if true
then
  echo multi
  case $((1)) in
    1) echo one
       ;;
    *) echo other
  esac
fi
'''

# script, expected output, expected status: things dash has not or does differently
EXPECT = [
    (r"set -o pipefail; false | true; echo $?; true | false | true; echo $?", "1\n1\n", 0),
    (r"set -o pipefail; (exit 3) | (exit 0); echo $?; set +o pipefail; false | true; echo $?", "3\n0\n", 0),
    (r"x=5; echo $((x++)) $x $((++x)) $x $((x--)) $((--x)) $((x=2,x*x))", "5 6 7 7 7 5 4\n", 0),
    (r"echo $'a\tb\x41\101\'q'", "a\tbAA'q\n", 0),
    (r"export x='a  b' y=$(echo 'c  d'); echo \"$y\"", "\"c d\"\n", 0),
    (r'f() { local a="1  2" b=$1; echo "$a|$b"; }; f "x  y"', "1  2|x  y\n", 0),
    ("x=привіт; echo ${#x} ${x#?} ${x%?}; case ї in ?) echo one;; esac", "6 ривіт приві\none\n", 0),
    (r"echo 'a\nb'; echo -e 'a\nb'; echo -n x; echo", "a\\nb\na\nb\nx\n", 0),
    (r"source ./nosuch 2>/dev/null; echo $?", "127\n", 0),
    (r"echo 'echo args $# $1' >s; source ./s a b; echo $#", "args 2 a\n0\n", 0),
    (r"kill -l 15; kill -l TERM; kill -l 143", "TERM\n15\nTERM\n", 0),
    (r"set -- 'it'\''s'; alias q=\"$1\"; alias q", "alias q='\"it'\\''s\"'\n", 0),
    (r"type cd; type nosuch 2>/dev/null; f() { :; }; type f",
     "cd is a shell builtin\nnosuch: not found\nf is a shell function\n", 0),
    (r"read x < /dev/null; echo $?; echo 'p q' | (read; echo $REPLY)", "1\np q\n", 0),
    (r"[ a b ] 2>/dev/null; echo $?; f() { return 300; }; f; echo $?", "2\n44\n", 0),
    (r"f() { f; }; f 2>/dev/null; echo no", "", 2),
    (r"echo $(( 1 + )) 2>/dev/null; echo no", "", 2),
    (r"echo ${bad!subst} 2>/dev/null; echo no", "", 2),
    ("echo $LINENO; echo; \necho $LINENO", "1\n\n2\n", 0),
    (r"help cd; help nosuch 2>/dev/null; echo $?",
     "cd: change the directory (cd - goes back) (shell builtin)\n1\n", 0),
    ("while :; do\n  (\n cat <<X\n$(echo in)\nX\n)\nbreak\ndone\necho $LINENO", "in\n9\n", 0),
    ("x=$(printf '%0100000d' 7); cat <<EOF | wc -c | tr -d ' '\n$x\nEOF", "100001\n", 0),
    (r"set -e; { echo a; } </nosuch 2>/dev/null; echo no", "", 2),
    (r"printf 'read x\nthe line\necho got $x\n' | sh", "got the line\n", 0),
    (r"for i in 1 2; do f() { break; }; f; echo $i; done", "1\n2\n", 0),
    (r"x=привіт; echo ${x##*[а-в]}; case ПРИВІТ in [А-Я]*) echo upper;; esac", "іт\nupper\n", 0),
    ("x=$(echo a; echo b >&2) 2>/dev/null; echo $x", "a\n", 0),
    (r"set -a; v=1; set +a; w=2; sh -c 'echo $v-$w'", "1-\n", 0),
]
