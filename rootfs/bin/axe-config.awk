# Accept plain values only. Never source legacy shell configuration.
function addr(s, a,n,i) {
    n=split(s,a,"[.]")
    if (n!=4) return 0
    for (i=1;i<=4;i++)
        if (a[i] !~ /^(0|[1-9][0-9]?[0-9]?)$/ || a[i]+0>255) return 0
    return 1
}
function domain(s) {
    return length(s)<=253 && s ~ /^[a-zA-Z0-9][a-zA-Z0-9.-]*$/ && s !~ /[.-]$|[.][.]/
}
{
    sub(/#.*/, "")
    sub(/^[ \t]+/, "")
    sub(/[ \t\r]+$/, "")
    if (!$0) next
}
mode=="dns" {
    if (NF==2 && $1=="nameserver" && addr($2)) { print $1,$2; dns++ }
    else if (NF==2 && $1=="search" && domain($2)) print $1,$2
    else bad=1
    next
}
{
    key=$0
    sub(/=.*/, "", key)
    override=(FILENAME==ARGV[2])
    if (!override && /^(TELNETD|MINISATIP|DROPBEAR)="(yes|no)"$/) early=1
    if (key ~ /^CFGVER[ \t]/) bad=1
    if (!override && (key=="EARLY_CUSTOMD" || key=="CUSTOMD")) {
        path=(key=="CUSTOMD" ? "/etc/sysconfig/customd" : "/etc/sysconfig/early-customd")
        cfg[key]=(!seen[FILENAME,key]++ && $0==key "=\"" path "\"" ? path : "-")
        next
    }
    if (key !~ /^(IPV4|IPV4_NETMASK|IPV4_BROADCAST|IPV4_GATEWAY|ETH_MTU|ETH_TXQUEUELEN|VLAN_ID|VLAN_IPV4|VLAN_NETMASK|NTPD_OPTS|SYSLOGD_OPTS)$/ &&
        (override || key !~ /^(CFGVER|HOSTNAME)$/)) {
        if (override) bad=1
        next
    }
    if (seen[FILENAME,key]++ || $0 !~ /^[A-Z0-9_]+="[A-Za-z0-9. :_-]*"$/) bad=1
    cfg[key]=substr($0,length(key)+3,length($0)-length(key)-3)
    if (override) usb[key]=1
}
function number(s,lo,hi) {
    return s ~ /^[1-9][0-9]*$/ && s+0>=lo && s+0<=hi
}
# Calculate IPv4 networks without non-portable awk bitwise extensions.
function network(ip,mask, a,b,i,n,host,first,last) {
    if (!addr(ip) || !addr(mask)) return ""
    split(ip,a,"[.]"); split(mask,b,"[.]")
    if (a[1]==0 || a[1]==127 || a[1]>=224) return ""
    for (i=1;i<=4;i++) {
        if (host && b[i]!=0) return ""
        if (b[i] !~ /^(255|254|252|248|240|224|192|128|0)$/) return ""
        if (b[i]!=255) host=1
        n=256-b[i]
        first=first (i==1?"":".") int(a[i]/n)*n
        last=last (i==1?"":".") (int(a[i]/n)*n+n-1)
    }
    if (first==ip || last==ip || first=="0.0.0.0" && mask=="0.0.0.0") return ""
    network_broadcast=last
    return first
}
END {
    if (bad) exit 1
    if (mode=="dns") { if (!dns) exit 1; exit 0 }
    ip=cfg["IPV4"]; mask=cfg["IPV4_NETMASK"]; gw=cfg["IPV4_GATEWAY"]
    # Early perexg templates predate both CFGVER and HOSTNAME.
    if (!("CFGVER" in cfg)) {
        if (!early || !seen[ARGV[1],"IPV4"]) exit 1
        cfg["CFGVER"]="legacy"
    } else if (cfg["CFGVER"] !~ /^([1-9]|1[0-5]|20|21)$/) exit 1
    if (!("HOSTNAME" in cfg) && cfg["CFGVER"]+0<8)
        cfg["HOSTNAME"]="satip-axe"
    if (!domain(cfg["HOSTNAME"]) || length(cfg["HOSTNAME"])>63) exit 1
    br="-"
    if (ip=="dhcp") { gw="-"; mask="-" }
    else {
        net=network(ip,mask)
        if (!net || (gw && (gw==ip || network(gw,mask)!=net))) exit 1
        br=network_broadcast
        if ((usb["IPV4_BROADCAST"] || (!usb["IPV4"] && !usb["IPV4_NETMASK"])) &&
            cfg["IPV4_BROADCAST"] && cfg["IPV4_BROADCAST"]!=br) exit 1
        if (!gw) gw="-"
    }
    mtu=cfg["ETH_MTU"]; q=cfg["ETH_TXQUEUELEN"]
    if (mtu=="") mtu=1500
    if (q=="") q=2000
    if (!number(mtu,576,1500) || !number(q,1,10000)) exit 1
    vid=cfg["VLAN_ID"]; vip=cfg["VLAN_IPV4"]; vm=cfg["VLAN_NETMASK"]
    if (vid!="" || vip!="" || vm!="") {
        if (!usb["VLAN_ID"] || !number(vid,1,4094) || !network(vip,vm)) exit 1
        if (ip!="dhcp" && (vip==ip || network(vip,mask)==net || network(ip,vm)==network(vip,vm))) exit 1
    } else vid=vip=vm="-"
    ntp=cfg["NTPD_OPTS"]; logopt=cfg["SYSLOGD_OPTS"]
    if (!sub(/^-p +/,"",ntp) || !domain(ntp)) ntp="-"
    if (!sub(/^-R +/,"",logopt) || split(logopt,dest,":")!=2 ||
        !addr(dest[1]) || !number(dest[2],1,65535)) logopt="-"
    print cfg["HOSTNAME"],gw,(cfg["EARLY_CUSTOMD"] ? cfg["EARLY_CUSTOMD"] : "-"),(cfg["CUSTOMD"] ? cfg["CUSTOMD"] : "-")
    print ip,mask,gw,mtu,q,vid,vip,vm,ntp,logopt,br
}
