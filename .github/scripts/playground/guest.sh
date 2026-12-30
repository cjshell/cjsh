#!/bin/sh
set -eu -o pipefail
cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCJSH_BUILD_TESTS=OFF -DCJSH_STATIC_LINK=ON
cmake --build /build --target cjsh --parallel 2

cd /src/.github/scripts/playground
root=$(mktemp -d)
chmod 755 "$root"
mkdir -p "$root"/bin "$root"/dev "$root"/proc "$root"/tmp "$root"/etc "$root"/home/web_user/.cache/cjsh/generated_completions
cp /busybox/busybox /build/cjsh "$root/bin/"
ln -s busybox "$root/bin/sh"
cp init "$root/"
cp -R home/. "$root/home/web_user/"
# Each paragraph becomes one editable command. cjsh uses the directory to detect duplicates.
awk 'BEGIN { RS = "" }
    {
        sub(/\n$/, "")
        gsub(/\\/, "\\\\\\\\")
        gsub(/\n/, "\\n")
        print "# cwd=/home/web_user"
        print
    }' history.txt > "$root/home/web_user/.cache/cjsh/history.txt"
chmod 600 "$root/home/web_user/.cache/cjsh/history.txt"
touch "$root/home/web_user/.cache/cjsh/.first_boot"
echo 'web_user:x:1000:1000:Playground:/home/web_user:/bin/cjsh' > "$root/etc/passwd"
echo 'web_user:x:1000:' > "$root/etc/group"

cp /assets/* /out/
cd "$root"
find . -print | cpio -o -H newc --owner=0:0 | gzip -9 > /out/initrd.gz
