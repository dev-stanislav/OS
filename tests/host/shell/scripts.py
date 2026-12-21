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
mkdir a a/b; mkdir a; echo $?; ls a
mkdir -p p/q/r p; echo $?; find p
mkdir -m 700 m; stat -c '%a %F' m; mkdir x/y; echo $?
mkdir r; rmdir r; ls -d r; echo $?; rmdir dir; echo $?; ls dir
mkdir -p d/e/f; rmdir -p d/e/f; ls -d d; echo $?
ls
ls -a dir
ls -A dir
ls -1 dir/sub fruits missing; echo $?
ls -d dir fruits
ls -R dir
ls -F; ls -p
ls -r dir; ls dir | cat
touch -d '2001-02-03 04:05:06' fruits; ls -l fruits | cut -d' ' -f1,2,5-
chmod 751 fruits; ls -l fruits | cut -c1-10; ln -s fruits l; ls -l l | sed 's/.*:.. //'
touch -d '2001-01-01' a1; touch -d '2002-01-01' a2; touch -d '2000-01-01' a0; ls -t a?; ls -tr a?
ls -S words fruits numbers; ls -Sr words fruits numbers
cp fruits copy; cmp fruits copy; echo $?
cp fruits dir; ls dir; cp fruits numbers dir/sub; ls dir/sub
cp dir new; echo $?; ls -d new
cp -r dir new; find new | sort; cp -r dir new; find new | sort
cp fruits fruits; echo $?; cat fruits
cp missing x; echo $?; cp fruits numbers words; echo $?
chmod 640 fruits; touch -d '2003-01-01' fruits; cp -p fruits kept; stat -c '%a %Y' kept
ln -s fruits link; cp link plain; stat -c %F plain; cp -P link other; stat -c %F other; cp -a link third; readlink third
cp -r dir dir/sub/again; echo $?
cp -n fruits numbers; cat numbers; cp -f fruits numbers; cmp fruits numbers
mv fruits renamed; ls; cat renamed
mv fruits numbers dir; ls dir; ls
mv fruits missing/x; echo $?; mv nothing x; echo $?
mv dir other; ls other; mv other dir/x; echo $?
mv -n fruits numbers; ls fruits; mv -f fruits numbers; cat numbers | head -n 1
mkdir t; mv dir t; find t | sort; mv t t/u; echo $?
rm fruits; ls fruits; echo $?; rm fruits; echo $?; rm -f fruits; echo $?
rm dir; echo $?; rm -r dir; echo $?; ls
rm -d dir; echo $?; mkdir e; rm -d e; echo $?; rm -rf dir missing; echo $?
rm; echo $?; rm -f; echo $?
rm -rf . 2>/dev/null; echo $?; ls | wc -l
printf 'n\n' | rm -i fruits 2>/dev/null; ls fruits; printf 'y\n' | rm -i fruits 2>/dev/null; ls fruits
ln fruits hard; stat -c %h fruits; ln fruits hard; echo $?; ln -f numbers hard; cmp numbers hard
ln -s dir d; ln -s ../fruits dir/f; cat d/f; readlink d; readlink dir/f; readlink fruits; echo $?
ln -s a b; ln -s c b; echo $?; ln -sf c b; readlink b; ln -s dir dd; ln -sfn fruits dd; readlink dd
realpath dir/../fruits | sed 's/.*\///'; realpath missing/x; echo $?
ln -s dir/sub s; basename "$(readlink -f s/../a.txt)"; readlink -f s/nothing | sed 's/.*dir/dir/'
touch new; stat -c '%s %F' new; touch -c none; ls none; echo $?
touch -d '2010-06-07 08:09:10' x; stat -c %Y x; touch -r x y; stat -c %Y y; touch -t 201106070809.10 z; stat -c %Y z
touch -d @86400 x; stat -c %Y x; touch -d 2020-02-30 x; echo $?
chmod 644 fruits; chmod u+x,g-r,o=w fruits; stat -c %a fruits; chmod a+X dir; stat -c %a dir
chmod 4755 fruits; stat -c '%a %A' fruits; chmod u-s,+t fruits; stat -c '%a %A' fruits; chmod g=u fruits; stat -c %a fruits
chmod -R go-rwx dir; find dir | sort | while read f; do stat -c '%a %n' "$f"; done
chmod 999 fruits; echo $?; chmod u+q fruits; echo $?; chmod 644 missing; echo $?; chmod; echo $?
umask 022; touch n; chmod =rw n; stat -c %a n; chmod +x n; stat -c %a n
stat -c '%n %s %f %h' fruits; stat -c '%%|%5s|%-8s|' fruits; stat missing; echo $?
date -u -d @0; date -u -d @1000000000 '+%Y-%m-%d %H:%M:%S %a %A %b %B %j %y %e %I %p %u %w %U %V %G %s %Z %z %% %T %D %F %R'
date -u -d '2024-02-29 12:00:00' +%s; date -u -d '2024-02-29' '+%c|%x|%X|%r|%h|%C|%k|%l|%n|%t'
date -u -d nonsense; echo $?; date -u -d @951782400 -R; date -u -d @951782400 -I
date -u -r fruits +%Y >/dev/null; echo $?
seq 3; seq 2 5; seq 1 2 8; seq 5 -2 -2; seq 3 1; seq -w 8 11; seq -s, 1 4; seq 1 0.5 3; seq -f '%03g' 1 3
seq; echo $?; seq x; echo $?; seq 1 0 3; echo $?; seq -w -1 1 1; seq 1.0 2
basename /a/b/c.txt; basename /a/b/c.txt .txt; basename /; basename a/; basename -a x/y z/w; basename -s .c a.c b.c; basename .txt .txt
basename; echo $?; basename a b c; echo $?; basename ''
dirname /a/b/c; dirname a; dirname /; dirname a/b/; dirname //a; dirname a//b x/y; dirname; echo $?
base64 fruits; base64 -w 0 fruits; echo; base64 -w 10 utf8; base64 empty; base64 fruits | base64 -d
printf 'aGVs bG8=' | base64 -d; echo $?; printf 'aGVs\nbG8=\n' | base64 -d; printf 'aGk' | base64 -d; echo $?; printf 'aG!s' | base64 -di
md5sum fruits numbers; md5sum < fruits; md5sum missing; echo $?; md5sum fruits > s; echo x >> fruits; md5sum -c s; echo $?
sha256sum fruits empty 'with space'; sha256sum fruits numbers | sha256sum -c; echo $?; echo bad | sha256sum -c; echo $?
seq 100000 | md5sum; seq 100000 | sha256sum; seq 30000 | base64 | base64 -d | cmp - /dev/null; echo $?
A=1 B=2 env -i C=3 env; env -i A=1 A=2 env; env -u HOME sh -c 'echo ${HOME-none}'; env false; echo $?; env nosuchprogram; echo $?
X=5 printenv X; printenv NOPE; echo $?; env X=1 printenv X; env -i printenv; echo $?
true x; echo $?; false; echo $?; yes | head -n 2; yes a b | head -n 1; echo -n x; echo -e 'a\tb'
printf '%s %d %x %5.2f|%-5s|%05d|%c\n' a 10 255 3.14159 ab 42 xyz; printf '%s\n' a b c; printf '%b' 'a\nb\0101\n'; printf %d x; echo $?
sleep 0; echo $?; sleep x; echo $?; sleep; echo $?; sleep 0.01 0.01; echo $?
test -f fruits; echo $?; test -d fruits; echo $?; [ a = b ]; echo $?; [ 1 -lt 2 ]; echo $?; [ a; echo $?
nice -n 5 nice; nice; nice -n 3 sh -c 'exit 4'; echo $?; nice nosuchprogram; echo $?
du -s missing; echo $?; mkdir e; head -c 10000 /dev/zero > e/f; du -k e/f; du -sb e/f; ln e/f e/g; du -a e | cut -f2 | sort
uname -s | wc -l; uname -m; uname -r; uname -n; hostname
whoami; id -u; id -g; id -G; id -un; id nosuchuser; echo $?
tar -cf a.tar dir fruits; tar -tf a.tar | sort; mkdir o; tar -xf a.tar -C o; diff -r dir o/dir; cmp fruits o/fruits; echo $?
tar cf a.tar dir; rm -r dir; tar xf a.tar dir/sub; find dir | sort; tar xf a.tar nothing; echo $?
tar -cf - fruits numbers | tar -tf -; tar -cf - fruits | tar -xOf -; tar -tf fruits; echo $?; tar -tf missing; echo $?
PATH=$PATH:/usr/bin; tar czf a.tgz dir; tar tzf a.tgz | sort; tar tf a.tgz | wc -l; mkdir o; tar xzf a.tgz -C o; diff -r dir o/dir; echo $?
tar cf a.tar --exclude='*.log' dir; tar tf a.tar | sort; mkdir o; tar xf a.tar -C o --strip-components=1; find o | sort
ln -s fruits l; ln fruits h; tar cf a.tar fruits h l; mkdir o; tar xf a.tar -C o; readlink o/l; stat -c %h o/h; ls o
kill -0 $$; echo $?; kill -0 999999999; echo $?; sh -c 'kill -TERM $$'; echo $?
""".strip("\n")


def split(text):
    """One script per line; a line ending in a backslash goes on.
"""
    scripts, current = [], ""
    for line in text.split("\n"):
        current += line
        if line.endswith("\\") or current.count("'") % 2:
            current += "\n"
            continue
        scripts.append(current)
        current = ""
    return scripts
