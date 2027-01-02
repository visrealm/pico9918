"""What a host CPU does to the VDP, recorded op by op for test/demos/player.c.

    0x00-0x03 v     write v to port 0-3
    0x10 lo hi      wait until active display line lo|hi<<8 is about to be drawn
    0x11            wait for the end of the frame
"""


class Stream:
    def __init__(self):
        self.ops = bytearray()
        self.frames = 0

    def port(self, p, v):
        self.ops += bytes((p, v & 0xFF))

    def reg(self, r, v):
        self.port(1, v)
        self.port(1, 0x80 | r)

    def vram(self, addr, data):
        """data at addr, split where the address counter would not carry into R#14"""
        data = bytes(data)
        while data:
            n = min(len(data), 0x4000 - (addr & 0x3FFF))
            self.reg(14, (addr >> 14) & 7)
            self.port(1, addr & 0xFF)
            self.port(1, 0x40 | ((addr >> 8) & 0x3F))
            for b in data[:n]:
                self.port(0, b)
            addr += n
            data = data[n:]

    def palette(self, index, r, g, b):
        """r, g and b are 0-7"""
        self.reg(16, index)
        self.port(2, (r << 4) | b)
        self.port(2, g)

    def wait_line(self, n):
        self.ops += bytes((0x10, n & 0xFF, n >> 8))

    def poll(self, mask):
        """a host polling the status register R#15 selects until a bit of mask is set"""
        self.ops += bytes((0x12, mask))

    def frame(self):
        self.ops.append(0x11)
        self.frames += 1

    def save(self, path):
        with open(path, "wb") as f:
            f.write(self.ops)


# 5x7 capitals and digits, a row a string, for captions drawn into bitmaps
FONT = {
    " ": ["", "", "", "", "", "", ""],
    "0": [" ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### "],
    "1": ["  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "],
    "2": [" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"],
    "3": ["#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### "],
    "4": ["   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "],
    "5": ["#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "],
    "6": ["  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### "],
    "7": ["#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   "],
    "8": [" ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### "],
    "9": [" ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  "],
    "A": [" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"],
    "B": ["#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### "],
    "C": [" ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### "],
    "D": ["#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### "],
    "E": ["#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"],
    "F": ["#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    "],
    "G": [" ### ", "#   #", "#    ", "# ###", "#   #", "#   #", " ####"],
    "H": ["#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"],
    "I": [" ### ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "],
    "J": ["  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  "],
    "K": ["#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #"],
    "L": ["#    ", "#    ", "#    ", "#    ", "#    ", "#    ", "#####"],
    "M": ["#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"],
    "N": ["#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #"],
    "O": [" ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "],
    "P": ["#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "],
    "R": ["#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #"],
    "S": [" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "],
    "T": ["#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "],
    "U": ["#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "],
    "V": ["#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  "],
    "W": ["#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # "],
    "X": ["#   #", "#   #", " # # ", "  #  ", " # # ", "#   #", "#   #"],
    "Y": ["#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  "],
    "Z": ["#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####"],
    "+": ["", "  #  ", "  #  ", "#####", "  #  ", "  #  ", ""],
    "-": ["", "", "", "#####", "", "", ""],
    ":": ["", "  #  ", "", "", "", "  #  ", ""],
}


def text_pixels(text, scale=1):
    """the (x, y) of every lit pixel of text, 6 columns a character"""
    out = []
    for i, ch in enumerate(text):
        for row, bits in enumerate(FONT[ch]):
            for col, c in enumerate(bits):
                if c == "#":
                    for sy in range(scale):
                        for sx in range(scale):
                            out.append(((i * 6 + col) * scale + sx, row * scale + sy))
    return out


def text_width(text, scale=1):
    return (len(text) * 6 - 1) * scale
