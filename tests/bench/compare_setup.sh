#!/bin/sh
# Gets and builds the programs and the public logs for compare.py. usage: compare_setup.sh DIR
# DIR must be out of the source tree. It gets approximately 4 GB. Linux x86-64 only.
# Packages (Debian names): g++ git curl unzip dpkg bubblewrap libpcre2-dev libarchive-dev libboost-dev
# The programs are research code from other persons. compare.py runs them in a sandbox (bubblewrap).
set -eu
[ $# = 1 ] || { echo "usage: compare_setup.sh DIR" >&2; exit 2; }
S=$(cd "$(dirname "$0")/../../samples" 2> /dev/null && pwd) || S=
mkdir -p "$1/bin" "$1/dl" "$1/logs" "$1/src"; cd "$1"
ZENODO=https://zenodo.org/api/records/8196385/files

# source NAME URL COMMIT
source_of() {
    [ -d "src/$1" ] && return
    git init -q "src/$1"
    git -C "src/$1" fetch -q --depth 1 "$2" "$3" && git -C "src/$1" checkout -q FETCH_HEAD
}
source_of Delog https://github.com/gaiusyu/Delog cc23df00eb398a7803900b3ca52990b39dbd0128
source_of LogLite https://github.com/benzhaotang/LogLite 68f851ef673ac6fa45f26513df08613151624bd2
# LogLite has a path of one compiler version, and it reserves 33 GB of memory.
sed -i 's,#include <c++/10/new>,#include <new>,; s/Reserved_Memory = [0-9.]*/Reserved_Memory = 2/' src/LogLite/LogLite-B/src/common/constants.h

X="g++ -std=c++17 -O3 -w"
D=src/Delog N=src/Delog/Baselines/Denum
$X -o bin/delog $D/compressor.cpp -lpcre2-8 -lstdc++fs -pthread -larchive & a=$!
$X -o bin/undelog $D/decompressor.cpp -lstdc++fs -pthread -larchive & b=$!
$X -include cstring -o bin/denum $N/Denum.cpp -lpcre2-8 -pthread & c=$!
$X -o bin/undenum $N/Denum_decompress.cpp -pthread -larchive & d=$!
$X -march=native -Isrc/LogLite/LogLite-B/src -o bin/loglite $(find src/LogLite/LogLite-B/src -name '*.cc') & e=$!
wait $a; wait $b; wait $c; wait $d; wait $e

curl -fsSL --retry 3 -o dl/clp.deb https://github.com/y-scope/clp/releases/download/v0.14.1/clp-core_0.14.1-1_amd64.deb
echo "b04653c8e4ccc6fcdbda37e1d8f626e2d0e9af2b8b54fa6dc00c629871a47a7f  dl/clp.deb" | sha256sum -c --quiet -
dpkg -x dl/clp.deb clp

# get NAME SUFFIX MD5: one LogHub set from Zenodo
get() {
    mkdir -p "dl/$1"
    curl -fsS --retry 3 -o "dl/$1.$2" "$ZENODO/$1.$2/content"
    echo "$3  dl/$1.$2" | md5sum -c --quiet -
    case $2 in zip) unzip -qo "dl/$1.$2" -d "dl/$1" ;; *) tar xzf "dl/$1.$2" -C "dl/$1" ;; esac
}
get Proxifier tar.gz 2612fce12cc3d16599ddb3db8e9c477a
get Zookeeper tar.gz 11458b4f9fa0911c238f5c1189d4f2d4
get Mac tar.gz e5d0558b6ec661c739e77c7ff1b71498
get HealthApp tar.gz cec2cca71da9c4f8e33eaa9b215f1b90
get HPC zip 15b3bcf44cf5c98e35451efa22a0de77
get OpenStack tar.gz 66bd42c07837a094d9b0ea2d036b5713
get Hadoop zip 34e28a9943704fd54933e2b455829fcc
get BGL zip 4452953c470f2d95fcb32d5f6e733f7a
for n in Proxifier Zookeeper Mac HealthApp HPC; do mv "dl/$n/$n.log" "logs/$n.log"; done
cat dl/OpenStack/openstack_abnormal.log dl/OpenStack/openstack_normal1.log dl/OpenStack/openstack_normal2.log > logs/OpenStack.log
find dl/Hadoop -name '*.log' | LC_ALL=C sort | xargs cat > logs/Hadoop.log
head -c 100000000 dl/BGL/BGL.log | sed '$d' > logs/BGL.log
# Six more logs that had no part in the work on logami: the first 100 MB of each, without the last part of a line
first() { head -c 100000000 | sed '$d' > "logs/$1.log"; }
get HDFS_v1 zip 76a24b4d9a6164d543fb275f89773260
get Android_v1 zip 3b35b3cc00d577a510cf9f416d59b3b3
first HDFS < dl/HDFS_v1/HDFS.log
first Android < dl/Android_v1/Android.log
curl -fsS --retry 3 -o dl/HDFS_v2.zip "$ZENODO/HDFS_v2.zip/content"
echo "fee2e2a1353abc5f9e30a4ab810d5b31  dl/HDFS_v2.zip" | md5sum -c --quiet -
unzip -p dl/HDFS_v2.zip node_logs/hadoop-hdfs-datanode-mesos-01.log 2> /dev/null | first HDFS2
# These archives are large: read only the start. Thus there is no test of the MD5 sum.
for n in Spark Thunderbird Windows; do
    curl -fsS "$ZENODO/$n.tar.gz/content" 2> /dev/null | tar xzO --wildcards '*.log' 2> /dev/null | first "$n"
done
# The logs that logami was developed with, if they are here
if [ -n "$S" ]; then
    for p in Apache:public/apache Linux:public/linux OpenSSH:public/openssh private-daemon:private/daemon private-mail:private/mail \
        private-authpriv:private/authpriv private-cron:private/cron private-firewall:private/firewall private-tacacs:private/tacacs; do
        if [ -f "$S/${p#*:}.log" ]; then ln -sf "$S/${p#*:}.log" "logs/${p%%:*}.log"; fi
    done
fi
ls -lL logs
