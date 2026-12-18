# -*- coding: utf-8 -*-
"""生成全部 UI 页面最坏情况预览，并逐页检查字符显示完整性。"""
import os
import re
from PIL import Image, ImageDraw

ROOT = r"f:\WorkBuddy_Project\display-auto-rotate"
OUT = os.path.join(ROOT, "ui_previews")
os.makedirs(OUT, exist_ok=True)
HH = open(os.path.join(ROOT, r"Winsp32_Screen_Controler\main\ui\font_cn.h"), encoding="utf-8").read()

def macro(name, default):
    m = re.search(r"#define\s+" + name + r"\s+(\d+)u?", HH)
    return int(m.group(1)) if m else default

AW, AH, ABPR = macro("FONT_CN_ASCII_W", 10), macro("FONT_CN_ASCII_H", 10), macro("FONT_CN_ASCII_BPR", 2)
CW, CH, CBPR = macro("FONT_CN_CJK_W", 20), macro("FONT_CN_CJK_H", 20), macro("FONT_CN_CJK_BPR", 3)
WW, WH, WBPR = macro("FONT_CN_WIDE_W", 30), macro("FONT_CN_WIDE_H", 20), macro("FONT_CN_WIDE_BPR", 4)

def hexmacro(name, default):
    m = re.search(r"#define\s+" + name + r"\s+0x([0-9A-Fa-f]+)u?", HH)
    return int(m.group(1), 16) if m else default

WCP = hexmacro("FONT_CN_WIDE_CP", 0x2AF7)

def arr(name):
    m = re.search(r"static const uint8_t " + name + r"\[\] = \{(.*?)\};", HH, re.S)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(1))]
A = arr("FONT_CN_ASCII")
D = arr("FONT_CN_CJK_DATA")
W = arr("FONT_CN_WIDE")
E = dict((int(a, 16), int(b, 16)) for a, b in re.findall(r"\{0x([0-9A-Fa-f]{4}),0x([0-9A-Fa-f]{4})\}", HH))

def glyph(cp):
    if 0x20 <= cp <= 0x7E:
        size = AH * ABPR
        return AW, AH, ABPR, A[(cp - 0x20) * size:(cp - 0x20) * size + size]
    if cp == WCP:
        return WW, WH, WBPR, W[:WH * WBPR]
    o = E.get(cp)
    return (CW, CH, CBPR, D[o:o + CH * CBPR]) if o is not None else (None, None, None, None)

def tw(s, sc=1):
    w = 0
    for c in s:
        gw, _, _, _ = glyph(ord(c))
        w += ((gw or 20) + 1) * sc
    return max(0, w - sc)

def th(s, sc=1):
    h = 0
    for c in s:
        _, gh, _, _ = glyph(ord(c))
        h = max(h, gh or 20)
    return h * sc

COL = {"C_BG":0,"C_WHITE":0xFFFF,"C_DIM":0x8410,"C_ACCENT":0x07FF,"C_OK":0x07E0,
       "C_WARN":0xFD20,"C_DL":0xFFE0,"C_GRID":0x2124,"C_CLOCK_BG":0x0000,
       "C_CLOCK_FG":0xF79E,"C_CLOCK_MIN":0xD77E}
def rgb(v):
    return (((v>>11)&31)*255//31, ((v>>5)&63)*255//63, (v&31)*255//31)
LW, LH, S = 240, 284, 2
ALL = []

class Page:
    def __init__(s, name, note=""):
        s.name, s.note = name, note
        s.img = Image.new("RGB", (LW*S, LH*S), rgb(COL["C_BG"]))
        s.d = ImageDraw.Draw(s.img)
        s.issues, s.texts, s.hidden = [], [], []
    def issue(s, msg):
        if msg not in s.issues: s.issues.append(msg)
    def rect(s, x, y, w, h, c):
        s.d.rectangle([x*S,y*S,(x+w)*S-1,(y+h)*S-1], fill=rgb(COL[c]))
    def text(s, x, y, t, c, sc=1, tag="text", visible=True):
        if not t: return
        miss = sorted(set(ch for ch in t if glyph(ord(ch))[0] is None))
        if miss: s.issue("字库缺字: " + "".join(miss))
        w, h = tw(t, sc), th(t, sc)
        if not visible:
            s.hidden.append((t, tag))
            return
        if x < 0 or y < 0 or x + w > LW or y + h > LH:
            s.issue("越界: '%s' @(%d,%d) %dx%d -> right=%d bottom=%d" % (t,x,y,w,h,x+w,y+h))
        s.texts.append((x,y,w,h,t,tag))
        cx = x
        for ch in t:
            gw, gh, bpr, g = glyph(ord(ch))
            if not g: cx += 12; continue
            for r in range(gh):
                for col in range(gw):
                    if g[r*bpr+(col>>3)] & (0x80>>(col&7)):
                        s.d.rectangle([(cx+col*sc)*S,(y+r*sc)*S,(cx+col*sc+sc)*S-1,(y+r*sc+sc)*S-1], fill=rgb(COL[c]))
            cx += (gw+1)*sc
    def right(s, xr, y, t, c, sc=1, tag="text", visible=True):
        s.text(xr-tw(t,sc), y, t, c, sc, tag, visible)
    def button(s, x, y, w, h, lab, c, tag="button"):
        s.rect(x,y,w,h,"C_BG")
        for a,b,ww,hh in [(x,y,w,2),(x,y+h-2,w,2),(x,y,2,h),(x+w-2,y,2,h)]: s.rect(a,b,ww,hh,c)
        sc = 2
        if tw(lab,sc) > w-4 or th(lab,sc) > h-4:
            sc = 1
        if tw(lab,sc) > w or th(lab,sc) > h:
            s.issue("按钮文案超出内框: '%s' %dx%d" % (lab, tw(lab,sc), th(lab,sc)))
        s.text(x+(w-tw(lab,sc))//2, y+(h-th(lab,sc))//2, lab, c, sc, tag)
    def wrapped(s, x, y, txt, maxw, lineh, c, top, bottom):
        line, w = "", 0
        for ch in txt:
            cw = tw(ch) + 1
            if w + cw > maxw and line:
                yy = y
                if yy + th(line) <= bottom: s.text(x,yy,line,c,1,"wrapped",yy+th(line)>top)
                y += lineh; line, w = "", 0
            line += ch; w += cw
        if line and y+th(line) <= bottom: s.text(x,y,line,c,1,"wrapped",y+th(line)>top)
    def back(s):
        # 与固件一致：30x20 单元格，右边缘距屏幕右侧 10px
        s.text(LW - 10 - 30, 6, "⫷", "C_DIM", 1, "back")
    def check_overlap(s):
        ts = [t for t in s.texts if t[5] not in ("back",)]
        for i in range(len(ts)):
            for j in range(i+1,len(ts)):
                x1,y1,w1,h1,a1,_ = ts[i]; x2,y2,w2,h2,a2,_ = ts[j]
                if x1 < x2+w2 and x2 < x1+w1 and y1 < y2+h2 and y2 < y1+h1:
                    s.issue("文字重叠: '%s' 与 '%s'" % (a1,a2))
    def save(s):
        s.check_overlap()
        s.img.save(os.path.join(OUT, s.name + ".png"))
        ALL.append(s)

def seg(p,x,y,h,c,col):
    t=max(2,h//7); w=h*55//100; half=h//2; vl=half-t
    bits={'0':63,'1':6,'2':91,'3':79,'4':102,'5':109,'6':125,'7':7,'8':127,'9':111,'-':64}.get(c,0)
    if bits&1:p.rect(x,y,w,t,col)
    if bits&2:p.rect(x+w-t,y+t,t,vl,col)
    if bits&4:p.rect(x+w-t,y+half,t,vl,col)
    if bits&8:p.rect(x,y+h-t,w,t,col)
    if bits&16:p.rect(x,y+half,t,vl,col)
    if bits&32:p.rect(x,y+t,t,vl,col)
    if bits&64:p.rect(x,y+half-t//2,w,t,col)
def pair(p,s,x,y,h,col):
    w=h*55//100; g=h*15//100
    seg(p,x,y,h,s[0],col); seg(p,x+w+g,y,h,s[1],col)
def head(p,title,compact=True):
    # 一级菜单传空串显示“设置”；二级页把页面名称放到同一顶行，20x20 字号。
    p.text(12,6,title or "设置","C_DIM",1,"title")
    p.rect(0,28,240,1,"C_GRID")
    if not compact: p.rect(0,74,240,1,"C_GRID")
    p.back()
def badge(p,x,y,q,col):
    z=54; p.rect(x,y,z,z,"C_BG"); cx,cy,hw=x+z//2,y+z//2,z//2-3
    p.rect(cx-hw,cy-hw,2*hw,2,col); p.rect(cx-hw,cy+hw-2,2*hw,2,col)
    p.rect(cx-hw,cy-hw,2,2*hw,col); p.rect(cx+hw-2,cy-hw,2,2*hw,col)
    ln=hw-6
    if q==0:p.rect(cx-ln,cy+hw-9,2*ln,5,"C_ACCENT")
    elif q==1:p.rect(cx+hw-9,cy-ln,5,2*ln,"C_ACCENT")
    elif q==2:p.rect(cx-ln,cy-hw+4,2*ln,5,"C_ACCENT")
    else:p.rect(cx-hw+4,cy-ln,5,2*ln,"C_ACCENT")

def clock(sync=True):
    p=Page("clock_%s" % ("synced" if sync else "unsynced"), "七段数码管时钟")
    p.img=Image.new("RGB",(LW*S,LH*S),rgb(COL["C_CLOCK_BG"])); p.d=ImageDraw.Draw(p.img)
    hh,mm=("23","59") if sync else ("--","--")
    pair(p,hh,12,12,124,"C_CLOCK_FG"); pair(p,mm,72,148,124,"C_CLOCK_MIN")
    p.save()
def sensor():
    p=Page("sensor_worst","传感器页最坏值 180°/600秒/-180.0/±9.99")
    p.text(12,6,"姿态传感器","C_DIM"); p.right(228,6,"USB 已连接","C_OK")
    p.rect(0,28,240,1,"C_GRID"); p.text(12,32,"旋转","C_DIM")
    p.text(12,52,"180","C_WHITE",2,"big"); badge(p,174,34,2,"C_DIM")
    p.text(12,96,"横屏","C_ACCENT"); p.rect(0,118,240,1,"C_GRID")
    for y,lab,val,c in [(124,"角度","-180.0","C_WHITE"),(146,"X 轴","-9.99","C_DIM"),(168,"Y 轴","+9.99","C_DIM"),(190,"Z 轴","-0.01","C_DIM")]:
        p.text(12,y,lab,"C_DIM"); p.text(72,y,val,c)
    p.text(12,214,"状态","C_DIM"); p.text(72,214,"晃动","C_WARN")
    p.text(12,236,"息屏","C_DIM"); p.text(72,236,"600 秒","C_WHITE"); p.right(228,236,"触摸唤醒","C_GRID")
    p.text(12,258,"Q2 · 180°","C_GRID"); p.right(228,258,"左滑设置","C_GRID")
    p.save()
def menu(scroll):
    name="menu_top" if scroll==0 else "menu_bottom"
    p=Page(name,"设置菜单滚动到%s" % ("顶部" if scroll==0 else "底部"))
    head(p,"")
    labs=["网络信息","固件更新","屏幕显示","系统"]
    for i,lab in enumerate(labs):
        y=36+i*64-scroll
        if y<36 or y+44>228: p.hidden.append((lab,"menu_item")); continue
        p.button(20,y,200,44,lab,"C_ACCENT")
    p.save()
    if scroll==0:
        for i in range(4):
            y0=36+i*64
            yb=y0-64
            ok0 = (36<=y0 and y0+44<=228)
            okb = (36<=yb and yb+44<=228)
            if not (ok0 or okb): p.issue("菜单项 %s 无法通过滚动完整显示" % labs[i])
    else:
        y=36+3*64-64
        if not (36<=y and y+44<=228): p.issue("菜单最后一项在最大滚动位置不完整")
def network(scroll):
    name="network_top" if scroll==0 else "network_bottom"
    p=Page(name,"网络信息滚动到%s" % ("顶部" if scroll==0 else "底部"))
    head(p,"网络信息")
    ssid="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdef"
    lines=[]; line=""
    for ch in ssid:
        if tw(line+ch)>216: lines.append(line); line=""
        line+=ch
    lines.append(line)
    p.text(12,36-scroll,"网络名称","C_DIM",1,"label",36-scroll+20>36 and 36-scroll<228)
    for i,ln in enumerate(lines):
        y=56+i*22-scroll
        p.text(12,y,ln,"C_WHITE",1,"ssid", 36<=y and y+20<=228)
    item_y0=56+len(lines)*22+8
    fields=[("状态","已连接","C_OK"),("IP 地址","255.255.255.255","C_WHITE"),("子网掩码","255.255.255.0","C_WHITE"),("网关","255.255.255.255","C_WHITE"),("DNS","255.255.255.255","C_WHITE"),("信号强度","-99 dBm","C_WHITE")]
    for i,(lab,val,col) in enumerate(fields):
        ty=item_y0+i*44-scroll; vy=ty+20
        p.text(12,ty,lab,"C_DIM",1,"label",36<=ty and ty+20<=228)
        p.right(228,vy,val,col,1,"value",36<=vy and vy+20<=228)
    p.save()
    maxscroll=item_y0+5*44+40-228
    last_vy=item_y0+5*44+20-maxscroll
    if not (36<=last_vy and last_vy+20<=228):
        p.issue("最后一项值在最大滚动位置不完整 (vy=%d)" % last_vy)
def display():
    p=Page("display","屏幕显示 600秒选中")
    head(p,"屏幕显示"); p.text(12,36,"息屏超时","C_DIM")
    labs=["30 秒","60 秒","120 秒","300 秒","600 秒","常亮"]
    for i,lab in enumerate(labs):
        y=58+i*22
        p.text(12,y,">" if i==4 else " ","C_OK"); p.text(36,y,lab,"C_OK" if i==4 else "C_WHITE")
    p.save()
def update(state):
    names={"DOWNLOADING":"update_downloading","UPDATE_AVAILABLE":"update_available","DOWNLOADED":"update_downloaded","FAILED":"update_failed"}
    p=Page(names[state],"固件更新状态 "+state)
    head(p,"固件更新")
    p.text(12,36,"当前版本","C_DIM"); p.text(100,36,"17.6.19","C_WHITE")
    p.text(12,58,"最新版本","C_DIM"); p.text(100,58,"99.99.999","C_ACCENT")
    st={"DOWNLOADING":"正在下载 99.99.999[直连]","UPDATE_AVAILABLE":"发现新版本 99.99.999","DOWNLOADED":"下载完成 99.99.999","FAILED":"升级失败:ESP_ERR_HTTP_CONNECT"}[state]
    p.wrapped(12,80,st,216,22,"C_WARN" if state=="FAILED" else "C_WHITE",36,224)
    if state=="DOWNLOADING":
        p.rect(20,148,200,12,"C_GRID"); p.rect(22,150,196,8,"C_OK")
        p.text(22,126,"100%","C_WHITE"); p.right(228,126,"用时 9999 秒","C_DIM")
    else:
        lab={"UPDATE_AVAILABLE":"更新","DOWNLOADED":"重启","FAILED":"重试"}[state]
        col={"UPDATE_AVAILABLE":"C_WARN","DOWNLOADED":"C_OK","FAILED":"C_WARN"}[state]
        p.button(20,192,200,44,lab,col)
    p.save()
def system():
    p=Page("system","系统页")
    head(p,"系统"); p.text(12,36,"固件版本","C_DIM"); p.text(100,36,"17.6.19","C_WHITE")
    p.button(20,60,200,44,"重启设备","C_WARN"); p.button(20,124,200,44,"写入模式","C_DL")
    p.save()

def pc_status(live=True):
    """页面 2：PC 硬件占用。live=True 用最坏值满格；False 为 WAIT/无数据。"""
    p=Page("pc_status_" + ("live" if live else "wait"),
           "PC 状态页 " + ("LIVE 最坏值" if live else "WAIT 无数据"))
    p.text(12,6,"PC 状态","C_DIM",1,"title")
    p.text(180,6,"LIVE" if live else "WAIT","C_OK" if live else "C_WARN",1,"status")
    p.rect(0,28,240,1,"C_GRID")
    rows=[("CPU",100),("内存",100),("GPU",100),("显存",100)]
    for i,(lab,pct) in enumerate(rows):
        y=40+i*34
        p.text(12,y,lab,"C_DIM",1,"label")
        p.rect(96,y+3,78,16,"C_GRID")
        p.rect(96,y+3,78*pct//100,16,"C_WARN" if pct>=80 else "C_ACCENT")
        p.text(180,y,("%d%%"%pct) if live else "--",
               "C_WHITE" if live else "C_DIM",1,"value")
    p.text(12,176,"网速","C_DIM",1,"label")
    p.text(60,176,"R9999 W9999" if live else "--","C_WHITE" if live else "C_DIM",1,"net")
    p.text(12,210,"磁盘","C_DIM",1,"label")
    p.text(60,210,"C R9999 W9999" if live else "--","C_WHITE" if live else "C_DIM",1,"disk")
    p.save()

clock(True); clock(False); sensor(); menu(0); menu(64); network(0); network(140)
display(); update("DOWNLOADING"); update("UPDATE_AVAILABLE"); update("DOWNLOADED"); update("FAILED"); system()
pc_status(True); pc_status(False)

# 拼图
ROWS = (len(ALL) + 2) // 3
sheet = Image.new("RGB",(LW*3,LH*ROWS),(255,255,255))
for i,p in enumerate(ALL):
    small = p.img.resize((LW,LH))
    sheet.paste(small,((i%3)*LW,(i//3)*LH))
sheet.save(os.path.join(OUT,"all_pages.png"))

report=[]
for p in ALL:
    status = "通过" if not p.issues else "存在问题"
    report.append("%s | %s | %s | 绘制文本块=%d | 滚动隐藏=%d" % (p.name, status, p.note, len(p.texts), len(p.hidden)))
    for it in p.issues: report.append("    - " + it)
open(os.path.join(OUT,"check_report.txt"),"w",encoding="utf-8").write("\n".join(report))
print("\n".join(report))
