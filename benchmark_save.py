"""Read only Victoria 3 save metadata and calculate a fixed 365-day window."""

import datetime as dt
from pathlib import Path
import re
import struct


_HEADER = re.compile(rb'SAV01(00|03)[0-9a-fA-F]{8}([0-9a-fA-F]{8})\r?\n')
_DATE_TOKEN = struct.pack('<HHH', 0x3245, 0x0001, 0x000c)
_EPOCH = dt.datetime(1, 1, 1)  # Use a non-leap year for all month/day arithmetic.


def _validate(date):
    if ((date.month, date.day) == (2, 29) or date.hour % 6 or
            date.minute or date.second or date.microsecond or date.tzinfo is not None):
        raise ValueError('存档日期不是有效的游戏 Tick')
    return date


def _from_days(year, days):
    # datetime arithmetic on the actual year would include Gregorian leap days.
    years, day = divmod(days, 365)
    if not 1 <= year + years <= 9999:
        raise ValueError('游戏日期超出范围')
    return (_EPOCH + dt.timedelta(days=day)).replace(year=year + years)


def read_date(path: Path) -> dt.datetime:
    with path.open('rb') as source:
        header = _HEADER.fullmatch(source.readline(26))
        if not header:
            raise ValueError('无法识别存档头，支持 SAV0100 文本和 SAV0103 二进制')
        size = int(header[2], 16)
        if not 0 < size <= 8 * 1024 * 1024:
            raise ValueError('存档元数据长度异常')
        meta = source.read(size)
    if len(meta) != size:
        raise ValueError('存档元数据不完整')

    if header[1] == b'03':
        if meta.count(_DATE_TOKEN) != 1:
            raise ValueError('二进制存档日期缺失或重复')
        offset = meta.index(_DATE_TOKEN) + len(_DATE_TOKEN)
        if len(meta) < offset + 4:
            raise ValueError('二进制存档日期不完整')
        hours, = struct.unpack_from('<i', meta, offset)
        days, hour = divmod(hours, 24)
        # Binary dates count 365-day years from the beginning of year -5000.
        date = _from_days(-5000, days).replace(hour=hour)
    else:
        fields = re.findall(rb'(?m)^[ \t]*game_date[ \t]*=([^\n]*)', meta)
        if len(fields) != 1 or not re.fullmatch(rb'\d{1,4}(?:\.\d{1,2}){2,3}', fields[0].strip()):
            raise ValueError('文本存档 game_date 缺失、重复或格式不正确')
        date = dt.datetime(*map(int, fields[0].split(b'.')))
    return _validate(date)


def custom_window(date: dt.datetime, days=120) -> tuple[dt.datetime, dt.datetime, str]:
    """Start on the first of next month and run one day past the final Tick."""
    _validate(date)
    if type(days) is not int or days <= 0:
        raise ValueError('测量天数必须为正整数')
    start = dt.datetime(date.year + date.month // 12, date.month % 12 + 1, 1)
    end_day = (start.replace(year=1) - _EPOCH).days + days
    end = _from_days(start.year, end_day)
    until = _from_days(start.year, end_day + 1)
    return start, end, f'{until.year}.{until.month}.{until.day}'
