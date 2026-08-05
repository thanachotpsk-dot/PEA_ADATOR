#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Build PEA_ADAPTOR_Timeline.ods by copying Devonix ZIP,
replacing rows in content.xml via string manipulation (no lxml).
"""

import zipfile, re, os
from datetime import date, timedelta

SRC = r"D:\WORKK\PEA\Devonix_HMI_Gantt.ods"
DST = r"D:\WORKK\PEA\PEA_ADAPTOR_Timeline.ods"

START = date(2026, 6, 1)
END   = date(2026, 8, 31)
NUM_DAYS = (END - START).days + 1
DAY_ABBR = ["M","T","W","T","F","S","S"]

TASKS = [
    ("1",   "ศึกษามาตรฐาน &amp; ออกแบบวงจร",                    "2026-06-01","2026-06-12","High",  "P"),
    ("1.1", "ศึกษามาตรฐาน IEC 61851-1 (CP Signal, States)", "2026-06-01","2026-06-03","High",  "C"),
    ("1.2", "ศึกษา CP Pilot Signal Generation (1kHz PWM)",   "2026-06-04","2026-06-05","High",  "C"),
    ("1.3", "ออกแบบ Schematic วงจร CP + Relay",              "2026-06-06","2026-06-08","High",  "C"),
    ("1.4", "ออกแบบวงจร ADC สำหรับ State Detection",         "2026-06-06","2026-06-08","High",  "C"),
    ("1.5", "ออกแบบวงจร Power Supply &amp; Protection",          "2026-06-09","2026-06-10","Medium","C"),
    ("1.6", "Review Schematic &amp; ปรับแก้",                     "2026-06-11","2026-06-12","High",  "C"),
    ("2",   "ออกแบบ PCB &amp; จัดทำบอร์ด",                       "2026-06-13","2026-06-30","High",  "P"),
    ("2.1", "วาง Layout PCB ใน EasyEDA",                     "2026-06-13","2026-06-17","High",  "C"),
    ("2.2", "Route สาย &amp; ตรวจ DRC",                           "2026-06-18","2026-06-20","High",  "C"),
    ("2.3", "Export Gerber &amp; Review",                         "2026-06-21","2026-06-22","High",  "C"),
    ("2.4", "สั่งผลิต PCB / Etching Board",                  "2026-06-23","2026-06-25","High",  "C"),
    ("2.5", "รอ PCB ผลิตเสร็จ",                               "2026-06-26","2026-06-30","Medium","C"),
    ("P",   "จัดซื้ออุปกรณ์ (Procurement)",                   "2026-06-16","2026-06-28","High",  "P"),
    ("P.1", "จัดทำ BOM (Bill of Materials)",                  "2026-06-16","2026-06-17","High",  "C"),
    ("P.2", "สั่งซื้อ ESP32, PZEM-004T, Relay, Connector",   "2026-06-18","2026-06-20","High",  "C"),
    ("P.3", "สั่งซื้อ Resistor, Capacitor, LED, Button",      "2026-06-18","2026-06-20","Medium","C"),
    ("P.4", "รอของมาส่ง &amp; ตรวจรับ",                           "2026-06-21","2026-06-28","Medium","C"),
    ("3",   "ประกอบอุปกรณ์ &amp; ทดสอบ HW",                      "2026-07-01","2026-07-09","High",  "P"),
    ("3.1", "บัดกรี Component ลง PCB",                        "2026-07-01","2026-07-03","High",  "C"),
    ("3.2", "ตรวจสอบ Solder Joint &amp; Short Circuit",          "2026-07-04","2026-07-04","High",  "C"),
    ("3.3", "ทดสอบ Power Supply &amp; Voltage Level",            "2026-07-05","2026-07-05","High",  "C"),
    ("3.4", "ทดสอบ CP Signal Output (1kHz PWM)",             "2026-07-06","2026-07-07","High",  "C"),
    ("3.5", "ทดสอบ ADC Reading &amp; State Detection",           "2026-07-08","2026-07-09","High",  "C"),
    ("4",   "พัฒนา Firmware หลัก",                            "2026-07-10","2026-07-22","High",  "P"),
    ("4.1", "Setup PlatformIO Project &amp; Pin Config",         "2026-07-10","2026-07-10","High",  "C"),
    ("4.2", "พัฒนา CP PWM Generation (LEDC)",                "2026-07-11","2026-07-13","High",  "C"),
    ("4.3", "พัฒนา State Machine (A/B/C/E/Diode Fault)",    "2026-07-14","2026-07-16","High",  "C"),
    ("4.4", "พัฒนา Auto-Recovery &amp; Fault Handling",          "2026-07-17","2026-07-20","High",  "C"),
    ("4.5", "Unit Test Firmware",                             "2026-07-21","2026-07-22","High",  "C"),
    ("5",   "พัฒนา Dashboard &amp; Energy Monitor",              "2026-07-23","2026-08-05","High",  "P"),
    ("5.1", "Config WiFi AP &amp; WebServer",                    "2026-07-23","2026-07-24","High",  "C"),
    ("5.2", "พัฒนาหน้า Dashboard HTML/CSS/JS",               "2026-07-25","2026-07-28","High",  "C"),
    ("5.3", "เชื่อมต่อ PZEM-004T (V/I/P/E)",                "2026-07-29","2026-07-31","High",  "C"),
    ("5.4", "แสดงค่า Real-time บน Dashboard",                "2026-08-01","2026-08-02","High",  "C"),
    ("5.5", "เพิ่ม Control Panel (Start/Stop/Set Current)",  "2026-08-03","2026-08-04","Medium","C"),
    ("5.6", "ทดสอบ Dashboard ครบทุก Feature",                "2026-08-05","2026-08-05","High",  "C"),
    ("6",   "ทดสอบระบบรวม (System Integration)",             "2026-08-06","2026-08-10","High",  "P"),
    ("6.1", "ทดสอบกับ EV Simulator",                         "2026-08-06","2026-08-07","High",  "C"),
    ("6.2", "ทดสอบกับรถยนต์ EV จริง",                        "2026-08-08","2026-08-09","High",  "C"),
    ("6.3", "ทดสอบ Safety &amp; Protection",                     "2026-08-10","2026-08-10","High",  "C"),
    ("7",   "จัดทำเอกสาร &amp; ส่งมอบ",                          "2026-08-11","2026-08-13","Medium","P"),
    ("7.1", "จัดทำ User Manual",                              "2026-08-11","2026-08-12","Medium","C"),
    ("7.2", "จัดทำรายงานทดสอบ &amp; ส่งมอบ",                     "2026-08-13","2026-08-13","High",  "C"),
]

def pd(s):
    return date(int(s[:4]), int(s[5:7]), int(s[8:10]))

# Cell builders — matching Devonix XML format exactly
def c_empty(rep=None):
    """Empty cell like Devonix: <table:table-cell/> or with repeat."""
    if rep and rep > 1:
        return f'<table:table-cell table:number-columns-repeated="{rep}"/>'
    return '<table:table-cell/>'

def c_styled_empty(style, rep=None):
    """Empty styled cell: <table:table-cell table:style-name="xx"/>"""
    r = f' table:number-columns-repeated="{rep}"' if rep and rep > 1 else ''
    return f'<table:table-cell table:style-name="{style}"{r}/>'

def c_val(style, text, rep=None):
    """Cell with value: matching Devonix format exactly."""
    r = f' table:number-columns-repeated="{rep}"' if rep and rep > 1 else ''
    s = f' table:style-name="{style}"' if style else ''
    return f'<table:table-cell{s} office:value-type="string"{r}><text:p>{text}</text:p></table:table-cell>'

def row(style, cells_str):
    s = f' table:style-name="{style}"' if style else ''
    return f'<table:table-row{s}>{cells_str}</table:table-row>'


def build_rows():
    rows = []

    # Row 1: spacer
    rows.append(row("ro1", c_empty(16384)))

    # Row 2: Project Name
    rows.append(row("ro2",
        c_empty() +
        c_val("ce35", "Project Name:") +
        c_val("ce10", "PEA ADAPTOR &#x2192; ESP32 EVSE Controller (IEC 61851-1)") +
        c_styled_empty("ce9", 2) +
        c_val("ce27", "Duration:") +
        c_val("ce29", "1/6/2026 - 31/8/2026") +
        c_styled_empty("ce1", 16384 - 7)
    ))

    # Row 3: Project Manager
    rows.append(row("ro3",
        c_empty() +
        c_val("ce35", "Project Manager :") +
        c_val("ce11", "PEA / Devonix") +
        c_styled_empty("ce9", 2) +
        c_val("ce28", "Doc.No.") +
        c_val("ce29", "PEA-TL-001  |  IEC 61851-1") +
        c_styled_empty("ce1", 16384 - 7)
    ))

    # Row 4: spacer
    rows.append(row("", c_empty(16384)))

    # Row 5: column headers
    hdr = c_empty()
    hdr += c_val("ce48","Task ID") + c_val("ce49","Task")
    hdr += c_val("ce48","Start Date") + c_val("ce48","End Date")
    hdr += c_val("ce48","Duration") + c_val("ce48","Priority")
    first = True
    for i in range(NUM_DAYS):
        d = START + timedelta(days=i)
        if d.day == 1 or i == 0:
            st = "ce34" if first else "ce25"; first = False
            hdr += c_val(st, d.strftime("%Y-%m-%d"))
        else:
            hdr += c_styled_empty("ce25")
    hdr += c_styled_empty("ce1", 16384 - 7 - NUM_DAYS)
    rows.append(row("ro5", hdr))

    # Row 6: Weeks
    wk_cells = c_styled_empty("ce16")
    w = 1; rem = NUM_DAYS
    while rem > 0:
        span = min(7, rem)
        wk_cells += c_val("ce30", f"Week {w}", span)
        w += 1; rem -= span
    wk_cells += c_styled_empty("ce1", 16384 - 1 - NUM_DAYS)
    rows.append(row("ro6", wk_cells))

    # Row 7: Day numbers
    dn = c_styled_empty("ce16")
    for i in range(NUM_DAYS):
        d = START + timedelta(days=i)
        dn += c_val("ce15", str(d.day))
    dn += c_styled_empty("ce1", 16384 - 1 - NUM_DAYS)
    rows.append(row("ro7", dn))

    # Row 8: Day of week
    dw = c_styled_empty("ce16")
    for i in range(NUM_DAYS):
        d = START + timedelta(days=i)
        st = "ce17" if d.weekday() >= 5 else "ce15"
        dw += c_val(st, DAY_ABBR[d.weekday()])
    dw += c_styled_empty("ce1", 16384 - 1 - NUM_DAYS)
    rows.append(row("ro8", dw))

    # Row 9: ISO dates
    iso = c_empty()
    for i in range(NUM_DAYS):
        d = START + timedelta(days=i)
        iso += c_val("ce2", d.strftime("%Y-%m-%d"))
    iso += c_styled_empty("ce1", 16384 - 1 - NUM_DAYS)
    rows.append(row("", iso))

    # Task rows
    for tid, name, s_str, e_str, priority, ttype in TASKS:
        s_date, e_date = pd(s_str), pd(e_str)
        dur = (e_date - s_date).days + 1
        day_s = (s_date - START).days + 1
        day_e = (e_date - START).days + 1

        tc = c_empty()
        if ttype == "P":
            tc += c_val("ce3", tid) + c_val("ce47", name)
            tc += c_val("ce4", s_str) + c_val("ce4", e_str)
            tc += c_val("ce3", str(dur)) + c_val("ce3", priority)
            goff, gs, mk, fc = 7, "ce12", "x", 7
        else:
            tc += c_val("ce5", tid) + c_styled_empty("ce6")
            tc += c_val("ce7", name)
            tc += c_val("ce8", s_str) + c_val("ce8", e_str)
            tc += c_val("ce5", str(dur)) + c_val("ce5", priority)
            goff, gs, mk, fc = 8, "ce13", "y", 8

        g_start = max(goff, day_s)
        g_end = min(day_e, NUM_DAYS)

        before = g_start - goff
        if before > 0:
            tc += c_styled_empty("ce1", before)

        bar = g_end - g_start + 1
        for _ in range(max(0, bar)):
            tc += c_val(gs, mk)

        after = (goff + NUM_DAYS - 1) - g_end
        if after > 0:
            tc += c_styled_empty("ce1", after)

        trail = 16384 - fc - NUM_DAYS
        if trail > 0:
            tc += c_styled_empty("ce1", trail)

        rows.append(row("", tc))

    # Trailing empty rows
    for _ in range(3):
        rows.append(row("", c_empty(16384)))

    return "\n".join(rows)


def main():
    with zipfile.ZipFile(SRC, 'r') as z:
        content = z.read('content.xml').decode('utf-8')

    # Find the first table's rows and replace them
    # Pattern: everything between the last </table:table-column> and </table:table>
    # within the first <table:table ...>...</table:table>

    # Find the FIRST table boundaries
    t1_start = content.index('<table:table ')
    t1_close = content.index('</table:table>', t1_start)

    # Find the end of column definitions within the first table only
    t1_section = content[t1_start:t1_close]
    rel_idx = t1_section.rfind('table:default-cell-style-name="ce1"/>')
    if rel_idx < 0:
        raise ValueError("Cannot find column definitions end in first table")
    col_end = t1_start + rel_idx
    col_end = content.index('>', col_end) + 1

    # Use the first table's closing tag
    table_close = t1_close

    # Replace rows section
    new_rows = build_rows()
    new_content = content[:col_end] + "\n" + new_rows + "\n" + content[table_close:]

    # Build output ODS
    with zipfile.ZipFile(SRC, 'r') as zin:
        with zipfile.ZipFile(DST, 'w', zipfile.ZIP_DEFLATED) as zout:
            # mimetype first, stored
            zout.writestr(
                zipfile.ZipInfo('mimetype', date_time=(2026,6,1,0,0,0)),
                'application/vnd.oasis.opendocument.spreadsheet',
                compress_type=zipfile.ZIP_STORED
            )
            for item in zin.infolist():
                if item.filename == 'mimetype':
                    continue
                if item.filename == 'content.xml':
                    zout.writestr(item, new_content.encode('utf-8'))
                else:
                    zout.writestr(item, zin.read(item.filename))

    print(f"Created: {DST}")
    print(f"Size: {os.path.getsize(DST):,} bytes")

main()
