"""Scripts that must behave the same with the MiniOS programs and with those
of the build machine.  They run under the shell of the build machine in a
directory with a few files; output and exit status are compared."""

FILES = {
    "fruits": "pear\napple\nfig\nbanana\napple\nCherry\ncherry\n",
    "numbers": "10\n9\n-3\n2.5\n0\n100\n2.50\n+4\n",
    "table": "bob:30:Berlin\nalice:25:Kyiv\ncarol:30:Lviv\ndave::Oslo\nnofield\n",
    "words": "one two  three\n four\tfive\n\nsix\n",
    "nonl": "first\nsecond",
    "empty": "",
    "utf8": "привіт світ\nnaïve café\n日本\n",
    "code.c": "int main(void)\n{\n    int x = 1;\n    return x + foo_bar(2);\n}\n",
    "dir/a.txt": "alpha\nbeta\n",
    "dir/b.log": "beta\ngamma\n",
    "dir/sub/deep.txt": "alpha deep\n",
    "dir/sub/Empty": "",
    "with space": "spaced\n",
}

SCRIPTS = r"""
cat fruits numbers
cat - < fruits
cat -n words nonl
cat missing fruits; echo $?
cat dir; echo $?
echo in | cat fruits - nonl
sort fruits
sort -r fruits
sort -u fruits
sort -f fruits
sort -fu fruits
sort -n numbers
sort -rn numbers
sort -t: -k2,2n -k1,1 table
sort -t: -k2 table
sort -t: -k3.2,3.3 table
sort -t: -k 2nr,2 -k3 table
sort -s -t: -k2,2 table
sort -c fruits; echo $?
sort fruits | sort -c; echo $?
printf '2K\n1M\n500\n1.5K\n3G\n' | sort -h
printf 'v1.10\nv1.9\nv1.2.3\n' | sort -V
printf 'b 2\na  10\na 9\n' | sort -k2n
printf 'b 2\na  10\na 9\n' | sort -k1,1 -k2,2n
sort -o fruits fruits; cat fruits
sort nonl empty
sort missing 2>/dev/null; echo $?
printf '0001\n1\n01.50\n1.5\n-0\n0\n' | sort -n
sort -b words
uniq fruits
sort fruits | uniq
sort fruits | uniq -c
sort fruits | uniq -d
sort fruits | uniq -u
sort -f fruits | uniq -i
sort -f fruits | uniq -ci
printf 'a x\nb x\nc y\n' | uniq -f1
printf 'ax\nbx\ncy\n' | uniq -s1
uniq < empty
cut -d: -f1 table
cut -d: -f1,3 table
cut -d: -f2- table
cut -d: -f-2 -s table
cut -d: --complement -f2 table
cut -d: -f1,2 --output-delimiter=' / ' table
cut -c1-3 fruits
cut -c2,4- fruits
cut -b2-3 utf8 
cut -f1 words
cut -d: -f3,1 table
tr a-z A-Z < fruits
tr -d aeiou < fruits
tr -s p < fruits
tr -s ' \t' '\n' < words
tr -cd 'a-z\n' < table
tr '[:lower:]' '[:upper:]' < fruits
tr -c 'a-z\n' _ < table
tr '\n' ' ' < fruits
tr abc x < fruits
tr -sc a-z '\n' < code.c
printf 'a\\b' | tr '\\' /
printf 'x-y' | tr -- - +
wc fruits
wc -l fruits numbers
wc -w words
wc -c < nonl
wc -m utf8
wc -L words
wc fruits missing 2>/dev/null; echo $?
wc < empty
head -n 2 fruits
head -3 fruits
head -c 5 fruits
head -n -5 fruits
head -c -10 fruits
head fruits numbers | head -n 12
head -q -n1 fruits numbers
head -n 1 fruits numbers
head -v -n1 fruits
seq 20 | head
tail -n 2 fruits
tail -3 fruits
tail -n +5 fruits
tail -c 6 fruits
tail -c +30 fruits
seq 20 | tail
seq 20 | tail -n +18
tail -n 1 nonl
tail -n 1 fruits nonl
tail -n 0 fruits
seq 30000 | tail -n 3
seq 30000 > big; tail -n 5000 big | wc
tail empty
echo hi | tee t1 t2; cat t1 t2; echo more | tee -a t1 >/dev/null; cat t1
seq 5 | xargs
seq 5 | xargs -n2 echo n
seq 3 | xargs -I{} echo 'item {} of {}'
printf "a 'b c' \"d e\" f\\\\ g\n" | xargs -n1 echo
printf 'a b\0c\0' | xargs -0 -n1 echo
true | xargs echo empty
true | xargs -r echo empty
echo x | xargs false; echo $?
echo x | xargs missing-program 2>/dev/null; echo $?
printf 'a b:c' | xargs -d: -n1 echo
cmp fruits fruits; echo $?
cmp fruits numbers; echo $?
cmp -s fruits numbers; echo $?
cmp -l fruits numbers 2>/dev/null | tr -s " " | sed "s/^ //"
cmp nonl empty 2>/dev/null; echo $?
cp fruits f2; echo more >> f2; diff -u fruits f2 | tail -n +3
sed 's/fig/FIG/; $d' fruits > f2; diff -u fruits f2 | tail -n +3
seq 40 > a; sed '3d;5s/$/x/;20,22d;39a new' a > b; diff -u a b | tail -n +3; diff -U1 a b | tail -n +3; diff -U0 a b | tail -n +3
diff -u nonl fruits | tail -n +3
printf 'first\nsecond\n' > x; diff -u nonl x | tail -n +3; diff -u x nonl | tail -n +3
diff -u empty fruits | tail -n +3; diff -u fruits empty | tail -n +3
diff -u fruits fruits; echo $?
diff -q fruits numbers; echo $?
diff -i -u fruits - < numbers >/dev/null; echo $?
printf 'A  b\n' > x; printf 'a b \n' > y; diff -qb x y; diff -qib x y; echo $?; printf 'Ab\n' > z; diff -qw x z; echo $?
cp -r dir dir2; echo z >> dir2/sub/deep.txt; rm dir2/a.txt; echo n > dir2/new; diff -qr dir dir2; echo $?
grep apple fruits
grep -n a fruits
grep -v a fruits
grep -c a fruits numbers
grep -i cherry fruits
grep -l apple fruits numbers table
grep -L apple fruits numbers table
grep -o 'a[a-z]' fruits
grep -on 'an' fruits
grep -w foo code.c; echo $?
grep -w foo_bar code.c
grep -x fig fruits
grep -E '^(pear|fig)$' fruits
grep -F 'x + foo' code.c
grep -e pear -e fig fruits
printf 'pear\nfig\n' > p; grep -f p fruits
grep -q fig fruits; echo $?
grep -q nothing fruits; echo $?
grep x missing 2>/dev/null; echo $?
grep -s fig missing fruits; echo $?
grep -r alpha dir | sort
grep -rl beta dir | sort
grep -rh alpha dir | sort
grep -r --include='*.log' beta dir
grep -H fig fruits
grep -hn fig fruits numbers
grep -A1 fig fruits
grep -B1 fig fruits
seq 30 | grep -C1 5
seq 30 | grep -nC1 5
seq 9 | grep -m 2 .
grep '' empty; echo $?
grep -c '' fruits
grep '[[:upper:]]' fruits table
grep '\.' numbers
grep 'a*' empty; echo $?
grep -E 'a{2,}|p{2}' fruits
grep -vc a fruits
echo 'a.b' | grep -F .
grep 'café' utf8
grep -o 'с.*т' utf8
printf 'a\0b\n' | grep a; echo $?
grep -x -F -e fig -e '' fruits
grep '\(p\)\1' fruits
sed s/a/A/ fruits
sed s/a/A/g fruits
sed s/a/A/2 fruits
sed 's/a/A/2g' fruits
sed -n 2p fruits
sed -n '2,4p' fruits
sed '2,4d' fruits
sed -n '$p' fruits
sed -n '/apple/,/banana/p' fruits
sed '/apple/!d' fruits
sed -n '/app/p;/fig/p' fruits
sed -n '2!p' fruits
sed 3q fruits
sed 's/\(.*\)e\(.*\)/\2[\1]/' fruits
sed -E 's/(.)(.)/\2\1/g' fruits
sed 's/a/&&/g' fruits
sed 's|a|/|g' fruits
sed 's/a/\//g' fruits
sed 's/a/x\
y/' fruits
sed 's/a/x\ny/' fruits
sed 'y/abc/xyz/' fruits
sed -e 's/a/1/' -e 's/b/2/' fruits
printf 's/a/1/\n# comment\n/fig/d\n' > s.sed; sed -f s.sed fruits
sed = nonl
sed 'a\
added' nonl
sed '1i\
before' nonl
sed '2c\
changed' fruits
sed '2,3c\
changed' fruits
sed '/fig/a after fig' fruits
sed '1~2d' fruits
sed '2,+1d' fruits
sed 'N;s/\n/+/' fruits
sed '$!N;$!D' fruits
sed -n '1!G;h;$p' fruits
sed ':a;N;$!ba;s/\n/,/g' fruits
sed 's/x*/-/g' fruits
sed 's/a*/x/g' fruits
sed -n 's/apple/&!/p' fruits
sed -n 'l' words
sed 's/pear/&/;t;d' fruits
sed '/fig/{s/f/F/;s/g/G/}' fruits
sed -n '/fig/{=;p;}' fruits
sed '2r nonl' fruits
sed 'n;d' fruits
sed '/fig/w out' fruits > /dev/null; cat out
sed 's/fig/x/w out' fruits > /dev/null; cat out
sed -i 's/fig/FIG/' fruits; cat fruits
sed -i.bak 1d fruits numbers; cat fruits numbers fruits.bak
sed -i '$d' fruits nonl empty; cat fruits nonl empty
sed -i 2q fruits; cat fruits
sed 5q5 fruits >/dev/null; echo $?
sed --expression='s/a/b/' fruits
sed 's/[/]/x/' dir/a.txt
sed 's/[a/]/x/' dir/a.txt
sed 's/A/b/I' fruits
sed '/APPLE/Id' fruits
sed s/a/b fruits 2>/dev/null; echo $?
sed 'x;p;x' nonl
sed 0~3d fruits
sed -n '/a/,/a/p' fruits
sed -n '3,1p' fruits
sed 's/café/tea/;y/ї/i/' utf8
find dir | sort
find dir -type f | sort
find dir -type d | sort
find dir -name '*.txt' | sort
find dir -iname 'empty'
find dir -name '*.txt' -o -name '*.log' | sort
find dir \( -name '*.txt' -o -name '*.log' \) -print | sort
find dir ! -name '*.txt' | sort
find dir -maxdepth 1 | sort
find dir -mindepth 2 | sort
find dir -empty
find dir -type f -exec echo got {} \; | sort
find dir -type f -name '*.txt' -exec cat {} + | sort
find dir -type f -size 0
find dir -size +0 -type f | sort
find dir -name sub -prune -o -print | sort
find dir -type f -name '*.txt' -delete; find dir | sort
find dir -delete; ls dir 2>/dev/null; echo $?
find missing 2>/dev/null; echo $?
find dir -type f -mtime -1 | sort
find dir -type f -mtime +1 | sort
touch -d '2020-01-01' old; find . -mtime +100; find . -newer old -name fruits
find dir -path '*sub*' | sort
find dir -perm 644 -type f | sort
chmod 600 fruits; find . -maxdepth 1 -perm 600; find . -perm -444 -name nonl; find . -maxdepth 1 -perm /111 -name dir
find dir -print0 | tr '\0' '\n' | sort
find dir -name a.txt -quit; echo $?
find . -name 'with*' -exec cat {} \;
find dir -false -o -name a.txt
find dir -name a.txt -a -type d
""".strip("\n")


def split(text):
    """One script per line; a line ending in a backslash goes on."""
    scripts, current = [], ""
    for line in text.split("\n"):
        current += line
        if line.endswith("\\") or current.count("'") % 2:
            current += "\n"
            continue
        scripts.append(current)
        current = ""
    return scripts
