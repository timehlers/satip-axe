# Older templates enabled world-wide exports by default.
{
    sub(/#.*/, "")
    sub(/^[ \t]+/, "")
    sub(/[ \t\r]+$/, "")
    if (/^CFGVER="(15|20|21)"$/) modern=1
    if (/^NFSD=/) { count++; enabled=($0=="NFSD=\"yes\"") }
    if (/^NFSD_HOTPLUG_EXPORT=/) {
        clients++
        if (/^NFSD_HOTPLUG_EXPORT="[^"]+"$/) {
            split($0,fields,"\"")
            client=fields[2]
        }
    }
}
END {
    if (count!=1 || !enabled || clients!=1) exit 1
    if (!modern && client=="*") exit 1
    if (client!="*") {
        n=split(client,a,"/")
        if (n>2 || (n==2 && (a[2]!~/^[1-9][0-9]?$/ || a[2]+0>32))) exit 1
        if (split(a[1],b,"[.]")!=4) exit 1
        for(i=1;i<=4;i++)
            if (b[i]!~/^(0|[1-9][0-9]?[0-9]?)$/ || b[i]+0>255) exit 1
    }
    print client
}
