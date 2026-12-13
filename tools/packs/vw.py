"""VW Group facts the pack builder needs that are public knowledge, not vehicle data: the diagnostic address
of each kind of control unit (the "01 Engine", "17 Instruments" numbering every VW tool shows) and the model
codes that sit at positions 7-8 of a VW VIN."""
import os, re
import xml.etree.ElementTree as ET

# (pattern on the unit's short name, address, English name) - first match wins
ADDRESSES = [
    (r"^EnginContrModul1", 0x01, "Engine electronics"), (r"^EnginContrModul2", 0x11, "Engine electronics 2"),
    (r"^EnginElectGroup", 0x01, "Engine electronics"), (r"^TransContrModul|^TransElect|^Trans\w*Gearb", 0x02, "Transmission electronics"),
    (r"^Brake1", 0x03, "Brake electronics"), (r"^BrakeBoost", 0x23, "Brake booster"),
    (r"^AirCondi", 0x08, "Air conditioning / heating"), (r"^CentrElect2", 0x4F, "Central electrics 2"),
    (r"^CentrElect", 0x09, "Central electrics"), (r"^AuxilParkiHeate|^AuxilHeate", 0x18, "Auxiliary heater"),
    (r"^AllWheelContr", 0x22, "All wheel drive"), (r"^LockElect", 0x05, "Access / start authorisation"),
    (r"^AccesStartInter", 0x05, "Access / start authorisation"), (r"^Kessy", 0x05, "Access / start authorisation"),
    (r"^SeatAdjusDriveSide", 0x06, "Seat adjustment driver side"), (r"^SeatAdjusPasseSide", 0x36, "Seat adjustment passenger side"),
    (r"^InforContrUnit1|^Navig|^RadioNavig", 0x5F, "Information electronics"), (r"^Radio", 0x56, "Radio"),
    (r"^SoundSyste", 0x47, "Sound system"), (r"^TVTuner", 0x57, "TV tuner"),
    (r"^ThermManag", 0xC5, "Thermal management"), (r"^ParkiAssis2", 0x76, "Park assist"), (r"^ParkiAssis", 0x10, "Parking aid"),
    (r"^AirbaUDS|^AirbaKWP|^Airba$", 0x15, "Airbag"), (r"^Airba2", 0x65, "Airbag 2"),
    (r"^MultiFunctSteerWheel", 0x16, "Steering column electronics"), (r"^SteerColumElect", 0x16, "Steering column electronics"),
    (r"^DashBoard", 0x17, "Instruments"), (r"^GatewUDS|^GatewKWP|^Gatew", 0x19, "Gateway"),
    (r"^SteerColumLocki", 0x2B, "Steering column lock"), (r"^SteerAssis", 0x44, "Power steering"),
    (r"^DoorElectDriveSide", 0x42, "Door electronics driver side"), (r"^DoorElectPasseSide", 0x52, "Door electronics passenger side"),
    (r"^DoorElectRearDriveSide|^DoorElectRearLeft", 0xBB, "Door electronics rear left"),
    (r"^DoorElectRearPasseSide|^DoorElectRearRight", 0xBC, "Door electronics rear right"),
    (r"^AdaptCruisContr", 0x13, "Distance regulation"), (r"^FrontSensoDriveAssisSyste", 0xA5, "Front sensors driver assistance"),
    (r"^LaneChangAssis|^ContrUnitLaneChangAssis", 0x3C, "Lane change assist"), (r"^CamerSysteRearView", 0x6C, "Rear view camera"),
    (r"^HeadlRegul", 0x55, "Headlight range control"), (r"^HighBeamAssis", 0x20, "High beam assist"),
    (r"^LightContrLeft2", 0xD6, "Light control left 2"), (r"^LightContrRight2", 0xD7, "Light control right 2"),
    (r"^LightContrLeft", 0xD6, "Light control left"), (r"^LightContrRight", 0xD7, "Light control right"),
    (r"^TelemCommuUnit", 0x75, "Telematics / emergency call"), (r"^Telep", 0x77, "Telephone"),
    (r"^TirePressMonit", 0x65, "Tire pressure monitoring"), (r"^DeckLidContrUnit", 0x6D, "Rear lid control"),
    (r"^SunRoof|^ContrModulForSunro|^ElectRoofContr", 0x0E, "Sunroof"), (r"^TrailFunct", 0x69, "Trailer function"),
    (r"^WheelDampeElect", 0x74, "Chassis control"), (r"^HeadUpDispl", 0x82, "Head-up display"),
    (r"^BatteRegul", 0x61, "Battery regulation"), (r"^BatteEnergContrModul", 0x8C, "Hybrid battery management"),
    (r"^HighVoltaBatteChargManag", 0xC6, "High-voltage charger"), (r"^BatteChargContrModul", 0xC6, "Battery charger"),
    (r"^DriveMotorContrModul", 0x51, "Electric drive"), (r"^OperaUDS|^Opera$", 0xA9, "Structure-borne sound / operating unit"),
    (r"^ActuaForStrucBorneSound", 0xA9, "Structure-borne sound actuator"), (r"^ActuaForExterNoise", 0xA9, "Exterior noise actuator"),
    (r"^SpeciFunct", 0x0F, "Special function"), (r"^SpeciVehicAssis", 0x8B, "Special vehicle assist"),
    (r"^MultiModul", 0x0F, "Multi-module"), (r"^GaragDoorOpene", 0xA5, "Garage door opener"),
    (r"^TorquSplitLeft", 0x8A, "Torque split left"), (r"^TorquSplitRight", 0x8A, "Torque split right"),
    (r"^Immob", 0x25, "Immobilizer"), (r"^BatteMonit", 0x61, "Battery monitoring"),
    (r"^TrailWeigh", 0x69, "Trailer weight detection"), (r"^BatteJunctBox", 0x8C, "Battery junction box"),
    (r"^CellModulContr", 0x8C, "Battery cell module"),
]

# VIN positions 7-8 -> what the car is (public; used to suggest a vehicle and a data project)
VIN_MODELS = {
    "AU": "Golf 7", "BA": "Golf 7", "5G": "Golf 7", "AM": "Golf Sportsvan", "CD": "Golf 8", "1K": "Golf 5 / Golf 6 / Jetta",
    "5K": "Golf 6", "AJ": "Golf 6", "1T": "Touran", "5T": "Touran 2", "5N": "Tiguan", "AD": "Tiguan 2", "BW": "Tiguan 2 LWB",
    "BU": "Jetta 7", "16": "Jetta 6", "3C": "Passat B6 / B7 / B8", "3G": "Passat B8", "3H": "Arteon", "35": "Passat CC",
    "A1": "T-Roc", "AW": "Polo 6", "6R": "Polo 5", "C1": "T-Cross", "13": "Scirocco", "7N": "Sharan 2", "2K": "Caddy 3",
    "SB": "Caddy 5", "2H": "Amarok", "7H": "Transporter T5", "7E": "Transporter T5", "SG": "Transporter T6", "SH": "Transporter T6",
    "AA": "up!", "5C": "Beetle", "7P": "Touareg 2", "CR": "Touareg 3", "CA": "Atlas", "3D": "Phaeton", "E1": "ID.3", "E2": "ID.4",
}


# VW product code (first two characters) -> VIN model codes of the same cars (public; positions 7-8 of the VIN)
PID_VIN = {"5G": ["AU", "BA", "BQ"], "5T": ["1T"], "55": ["AD", "BW", "BJ"], "17": ["BU"], "5N": ["5N"], "1K": ["1K", "AJ"],
           "5K": ["1K", "AJ", "5K"], "1T": ["1T"], "3C": ["3C"], "3G": ["3G", "3C", "CB"], "3H": ["3H"], "7N": ["7N"],
           "2K": ["2K"], "6R": ["6R"], "6C": ["6C"], "5H": ["CD"], "2H": ["2H"], "7H": ["7H", "7E"],
           "7E": ["SG", "SH", "7E"], "1S": ["AA"], "5C": ["5C"], "7P": ["7P"], "76": ["CR"], "3D": ["3D"], "13": ["13"],
           "1Q": ["1Q"], "16": ["16"], "35": ["35"], "5E": ["NE"], "3V": ["NP", "3V"], "NS": ["NS"], "6V": ["NJ"], "5L": ["5L"],
           "1Z": ["1Z"], "3T": ["3T"], "5J": ["5J"], "5F": ["5F", "KL"], "KL": ["KL"], "6F": ["KJ"], "57": ["5P", "KN"]}


def unit_address(name, canreq=0):
    """VW diagnostic address and readable name of a control unit, from its short name (BV_DashBoardUDS)"""
    core = re.sub(r"^(BV|EV)_", "", name)
    for pat, addr, nice in ADDRESSES:
        if re.search(pat, core): return addr, nice
    return None, None


def readable(name):
    """BV_DoorElectDriveSideUDS -> 'Door Elect Drive Side' (fallback name)"""
    core = re.sub(r"^(BV|EV)_", "", name)
    core = re.sub(r"(UDS|KWP2000CAN20|KWP2000CAN16|KWP2000KLINE|KWP1281KLINE)$", "", core)
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", " ", core)


def pair_ids(ids):
    """{"req": [...], "resp": [...]} -> [(req, resp)], the way the unit is best reached first:
    11-bit ids (response 0x6A / 0x08 / 0x20 higher), then 29-bit: VW UDS on CAN 17FC00xx -> 17FE00xx, the OBD
    pair 18DAxxF1 -> 18DAF1xx, and the other 29-bit families (response 0x20000 higher; newer lines, some on CAN FD)."""
    rq, rs = ids.get("req", []), ids.get("resp", [])
    if len(rq) == 1 and len(rs) == 1 and rq[0] <= 0x7FF and rs[0] <= 0x7FF: return [(rq[0], rs[0])]
    out = []
    for a in rq:
        if a <= 0x7FF:
            b = next((b for b in rs if b <= 0x7FF and b - a in (0x6A, 0x08, 0x20)), None)
            if b is None and len(rq) == 1 and len(rs) == 1: b = rs[0]
        elif (a & 0xFFFF0000) == 0x18DA0000:
            w = 0x18DA0000 | (a & 0xFF) << 8 | (a >> 8 & 0xFF); b = w if w in rs else None
        else:
            b = a + 0x20000 if a + 0x20000 in rs else None
        if b is not None: out.append((a, b))
    def rank(p):
        a = p[0]
        return 0 if a <= 0x7FF else 1 if (a & 0xFFFFFF00) == 0x17FC0000 or (a & 0xFFFF0000) == 0x17FC0000 else 2 if (a & 0xFFFF0000) == 0x18DA0000 else 3
    return sorted(out, key=rank)


def tp20_address(name, ll):
    """TP 2.0 logical address of a KWP 2000 on CAN unit = its VW diagnostic address"""
    if not re.search(r"KWP2000CAN20$", name): return None
    a, _ = unit_address(name)
    return a


BRANDS = {"VW": "VW", "AU": "Audi", "SK": "Škoda", "SE": "SEAT", "VN": "VW Commercial", "BY": "Bentley", "LB": "Lamborghini",
          "MN": "MAN", "BG": "Bugatti", "SV": "Škoda"}


AUDI_CHASSIS = {"B8": "A4/A5 B8", "B9": "A4/A5 B9", "C7": "A6/A7 C7", "C8": "A6/A7 C8", "D4": "A8 D4", "D5": "A8 D5"}


def clean_model(n, brand=""):
    """'A7 Tiguan / MQB-A2 (SUV)' -> 'Tiguan', 'AB3 Cabrio [EOP]' -> 'A3 Cabrio', 'B9 Limousine' -> 'A4 B9 Limousine' stays readable"""
    n = re.sub(r"\s*\[.*?\]", "", n)
    n = re.sub(r"\s*/\s*(MQB|MLB|MEB|PQ|PPE|MSB)[\w-]*.*$", "", n)                    # platform after a slash
    n = re.sub(r"\s*\((SUV|MPV|Limo|Lim|Sedan|Hatch)\)", "", n)
    n = re.sub(r"(?i)\b(Mexi[ck]o|Russland|Brasilien|China|CKD|ME|RU|NAR|LA|EU|CN|LWB|SWB|NWB)\b", "", n)
    n = re.sub(r"^(VW\d{3}\s+)?A(\d)\s+Golf\b", r"Golf \2", n)                         # A7 Golf = Golf 7
    if brand != "Audi": n = re.sub(r"^(VW\d{3}\s+)?A\d\s+", "", n)                     # VW platform generation prefix
    n = re.sub(r"^\(?([BCD]\d{1,2})\)?\s+(?!\(?A\d)", lambda m: AUDI_CHASSIS.get(m.group(1), m.group(1)) + " ", n)   # B9 -> A4/A5 B9
    n = re.sub(r"^\(([BCD]\d{1,2})\)\s+", r"\1 ", n)
    n = re.sub(r"\b(Q\d)NF(_NF)?\b", r"\1", n)
    n = re.sub(r"^AB(\d)\b", r"A3 Mk\1", n)                                              # Audi AB3 = A3 3rd generation (8V)
    n = re.sub(r"\s{2,}", " ", n).strip(" /-,")
    return n


def project_info(proj):
    """(title, [VIN model codes and product codes], [product codes]) of an MCD project, from PRNR-INFO.xml"""
    names = []; ids = []
    p = os.path.join(proj, "PRNR-INFO.xml")
    if os.path.exists(p):
        root = ET.parse(p).getroot()
        for v in root.iter("VEHICLE"):
            n = (v.findtext("NAME") or "").strip(); pid = (v.findtext("PRODUCT-ID") or "").strip()
            if n and n not in names: names.append(n)
            if pid: ids.append(pid)
    brand = BRANDS.get(os.path.basename(os.path.normpath(proj))[:2].upper(), "")
    clean = []
    for n in names:
        c = clean_model(n, brand)
        if c and c.lower() not in [x.lower() for x in clean]: clean.append(c)
    # VIN model codes: for Audi, SEAT, CUPRA and most Skoda lines the product code is the VIN code plus one
    # character ("8V0" -> ...8V...); VW passenger cars use their own VIN codes (PID_VIN). Both are listed.
    pids = sorted(set(ids))
    vins = set()
    for pid in pids:
        vins.add(pid[:2])
        vins.update(PID_VIN.get(pid[:2], []))
    vins = sorted(vins)
    title = ", ".join(clean[:6]) + (" …" if len(clean) > 6 else "")
    if brand and title: title = brand + " " + title
    return title or os.path.basename(os.path.normpath(proj)), vins, pids
