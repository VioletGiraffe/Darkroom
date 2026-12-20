#!/usr/bin/env python3
"""Prints the TIFF tag structure of TIFF-based camera raws: DNG, NEF, ARW, CR2, PEF, 3FR, ORF, RW2 and the like.

Reads the file itself, without LibRaw: every IFD in the chain, their SubIFDs and the EXIF and GPS IFDs, known tags named.
For what LibRaw makes of a file, see tools/libraw-info.
- Maker notes are not followed: a preview stored inside one (Leica, Olympus) does not show.
- Classic TIFF only, no BigTIFF.
- A JPEG-compressed image shows the frame header of its first strip or tile only.

Usage: python scripts/tiff_tags.py <file>... [--max-values N]
"""
import argparse
import mmap
import struct
import sys

# TIFF, EXIF and DNG tags share one number space; GPS tags have their own
NAMES = {254: 'NewSubfileType', 256: 'Width', 257: 'Height', 258: 'BitsPerSample', 259: 'Compression', 262: 'Photometric',
         271: 'Make', 272: 'Model', 273: 'StripOffsets', 274: 'Orientation', 277: 'SamplesPerPixel', 278: 'RowsPerStrip',
         279: 'StripByteCounts', 282: 'XResolution', 283: 'YResolution', 284: 'PlanarConfig', 296: 'ResolutionUnit',
         305: 'Software', 306: 'DateTime', 315: 'Artist', 317: 'Predictor', 322: 'TileWidth', 323: 'TileLength',
         324: 'TileOffsets', 325: 'TileByteCounts', 330: 'SubIFDs', 339: 'SampleFormat', 513: 'JPEGOffset', 514: 'JPEGLength',
         529: 'YCbCrCoefficients', 530: 'YCbCrSubSampling', 531: 'YCbCrPositioning', 532: 'ReferenceBlackWhite', 700: 'XMP',
         33421: 'CFARepeatPatternDim', 33422: 'CFAPattern', 33432: 'Copyright', 33434: 'ExposureTime', 33437: 'FNumber',
         34665: 'ExifIFD', 34675: 'ICCProfile', 34850: 'ExposureProgram', 34853: 'GPSIFD', 34855: 'ISO', 34864: 'SensitivityType',
         34865: 'StandardOutputSensitivity', 36864: 'ExifVersion', 36867: 'DateTimeOriginal', 36868: 'CreateDate',
         36880: 'OffsetTime', 36881: 'OffsetTimeOriginal', 36882: 'OffsetTimeDigitized', 37121: 'ComponentsConfiguration',
         37377: 'ShutterSpeedValue', 37378: 'ApertureValue', 37379: 'BrightnessValue', 37380: 'ExposureCompensation',
         37381: 'MaxApertureValue', 37383: 'MeteringMode', 37384: 'LightSource', 37385: 'Flash', 37386: 'FocalLength',
         37500: 'MakerNote', 37510: 'UserComment', 37520: 'SubSecTime', 37521: 'SubSecTimeOriginal', 37522: 'SubSecTimeDigitized',
         40960: 'FlashpixVersion', 40961: 'ColorSpace', 40962: 'PixelXDimension', 40963: 'PixelYDimension',
         40965: 'InteropIFD', 41495: 'SensingMethod', 41728: 'FileSource', 41729: 'SceneType', 41985: 'CustomRendered',
         41986: 'ExposureMode', 41987: 'WhiteBalance', 41988: 'DigitalZoomRatio', 41989: 'FocalLengthIn35mmFormat',
         41990: 'SceneCaptureType', 41991: 'GainControl', 41992: 'Contrast', 41993: 'Saturation', 41994: 'Sharpness',
         42016: 'ImageUniqueID', 42032: 'OwnerName', 42033: 'BodySerialNumber', 42034: 'LensSpecification', 42035: 'LensMake',
         42036: 'LensModel', 42037: 'LensSerialNumber',
         50706: 'DNGVersion', 50707: 'DNGBackwardVersion', 50708: 'UniqueCameraModel', 50709: 'LocalizedCameraModel',
         50710: 'CFAPlaneColor', 50711: 'CFALayout', 50712: 'LinearizationTable', 50713: 'BlackLevelRepeatDim',
         50714: 'BlackLevel', 50715: 'BlackLevelDeltaH', 50716: 'BlackLevelDeltaV', 50717: 'WhiteLevel', 50718: 'DefaultScale',
         50719: 'DefaultCropOrigin', 50720: 'DefaultCropSize', 50721: 'ColorMatrix1', 50722: 'ColorMatrix2',
         50723: 'CameraCalibration1', 50724: 'CameraCalibration2', 50725: 'ReductionMatrix1', 50726: 'ReductionMatrix2',
         50727: 'AnalogBalance', 50728: 'AsShotNeutral', 50729: 'AsShotWhiteXY', 50730: 'BaselineExposure', 50731: 'BaselineNoise',
         50732: 'BaselineSharpness', 50733: 'BayerGreenSplit', 50734: 'LinearResponseLimit', 50735: 'CameraSerialNumber',
         50736: 'LensInfo', 50737: 'ChromaBlurRadius', 50738: 'AntiAliasStrength', 50739: 'ShadowScale', 50740: 'DNGPrivateData',
         50741: 'MakerNoteSafety', 50778: 'CalibrationIlluminant1', 50779: 'CalibrationIlluminant2', 50780: 'BestQualityScale',
         50781: 'RawDataUniqueID', 50827: 'OriginalRawFileName', 50829: 'ActiveArea', 50830: 'MaskedAreas',
         50831: 'AsShotICCProfile', 50931: 'CameraCalibrationSignature', 50932: 'ProfileCalibrationSignature',
         50936: 'ProfileName', 50937: 'ProfileHueSatMapDims', 50938: 'ProfileHueSatMapData1', 50939: 'ProfileHueSatMapData2',
         50940: 'ProfileToneCurve', 50941: 'ProfileEmbedPolicy', 50942: 'ProfileCopyright', 50964: 'ForwardMatrix1',
         50965: 'ForwardMatrix2', 50966: 'PreviewApplicationName', 50967: 'PreviewApplicationVersion',
         50968: 'PreviewSettingsName', 50969: 'PreviewSettingsDigest', 50970: 'PreviewColorSpace', 50971: 'PreviewDateTime',
         50972: 'RawImageDigest', 50973: 'OriginalRawFileDigest', 50974: 'SubTileBlockSize', 50975: 'RowInterleaveFactor',
         50981: 'ProfileLookTableDims', 50982: 'ProfileLookTableData', 51008: 'OpcodeList1', 51009: 'OpcodeList2',
         51022: 'OpcodeList3', 51041: 'NoiseProfile', 51089: 'OriginalDefaultFinalSize', 51090: 'OriginalBestQualityFinalSize',
         51091: 'OriginalDefaultCropSize', 51107: 'ProfileHueSatMapEncoding', 51108: 'ProfileLookTableEncoding',
         51109: 'BaselineExposureOffset', 51110: 'DefaultBlackRender', 51111: 'NewRawImageDigest', 51112: 'RawToPreviewGain',
         51125: 'DefaultUserCrop', 51177: 'DepthFormat', 51178: 'DepthNear', 51179: 'DepthFar', 51180: 'DepthUnits',
         51181: 'DepthMeasureType', 51182: 'EnhanceParams',
         52525: 'ProfileGainTableMap', 52526: 'SemanticName', 52528: 'SemanticInstanceID', 52529: 'CalibrationIlluminant3',
         52530: 'CameraCalibration3', 52531: 'ColorMatrix3', 52532: 'ForwardMatrix3', 52533: 'IlluminantData1',
         52534: 'IlluminantData2', 52535: 'IlluminantData3', 52536: 'MaskSubArea', 52537: 'ProfileHueSatMapData3',
         52538: 'ReductionMatrix3', 52543: 'RGBTables', 52544: 'ProfileGainTableMap2', 52545: 'JUMBF',
         52547: 'ColumnInterleaveFactor', 52548: 'ImageSequenceInfo', 52550: 'ImageStats', 52551: 'ProfileDynamicRange',
         52552: 'ProfileGroupName', 52553: 'JXLDistance', 52554: 'JXLEffort', 52555: 'JXLDecodeSpeed'}
GPS_NAMES = {0: 'GPSVersionID', 1: 'GPSLatitudeRef', 2: 'GPSLatitude', 3: 'GPSLongitudeRef', 4: 'GPSLongitude',
             5: 'GPSAltitudeRef', 6: 'GPSAltitude', 7: 'GPSTimeStamp', 8: 'GPSSatellites', 9: 'GPSStatus', 10: 'GPSMeasureMode',
             11: 'GPSDOP', 12: 'GPSSpeedRef', 13: 'GPSSpeed', 14: 'GPSTrackRef', 15: 'GPSTrack', 16: 'GPSImgDirectionRef',
             17: 'GPSImgDirection', 18: 'GPSMapDatum', 27: 'GPSProcessingMethod', 29: 'GPSDateStamp', 30: 'GPSDifferential',
             31: 'GPSHPositioningError'}
COMPRESSION_NAMES = {1: 'none', 6: 'old JPEG', 7: 'JPEG', 8: 'deflate', 32773: 'PackBits', 34892: 'lossy JPEG', 52546: 'JPEG XL'}
PHOTOMETRIC_NAMES = {0: 'WhiteIsZero', 1: 'BlackIsZero', 2: 'RGB', 6: 'YCbCr', 32803: 'CFA', 34892: 'LinearRaw'}
OPCODE_NAMES = {1: 'WarpRectilinear', 2: 'WarpFisheye', 3: 'FixVignetteRadial', 4: 'FixBadPixelsConstant', 5: 'FixBadPixelsList',
                6: 'TrimBounds', 7: 'MapTable', 8: 'MapPolynomial', 9: 'GainMap', 10: 'DeltaPerRow', 11: 'DeltaPerColumn',
                12: 'ScalePerRow', 13: 'ScalePerColumn', 14: 'WarpRectilinear2'}
TYPE_SIZES = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8, 13: 4}
TYPE_FORMATS = {1: 'B', 3: 'H', 4: 'I', 6: 'b', 8: 'h', 9: 'i', 11: 'f', 12: 'd', 13: 'I'}
OFFSET_TAGS = (273, 279, 324, 325)
SUB_IFD_TAGS = (330, 34665, 34853)


class TiffFile:
    def __init__(self, data, max_values):
        if data[:2] not in (b'II', b'MM'):
            raise ValueError('not a TIFF-based file: starts with %r' % bytes(data[:4]))
        self.data = data
        self.order = '<' if data[:2] == b'II' else '>'
        if self.unpack('H', 2)[0] == 43:
            raise ValueError('BigTIFF is not supported')
        self.max_values = max_values
        self.seen = set()

    def unpack(self, fmt, offset):
        return struct.unpack_from(self.order + fmt, self.data, offset)

    def values(self, typ, count, offset):
        if typ == 2:
            return bytes(self.data[offset:offset + count]).split(b'\0')[0].decode('latin1')
        shown = min(count, self.max_values)
        if typ in (5, 10):
            pairs = self.unpack(('ii' if typ == 10 else 'II') * shown, offset)
            values = [round(a / b, 5) if b else None for a, b in zip(pairs[::2], pairs[1::2])]
        elif typ in (1, 7) and count > self.max_values:
            return '<%d bytes>' % count
        elif typ in TYPE_FORMATS:
            values = list(self.unpack(TYPE_FORMATS[typ] * shown, offset))
        else:
            return '<type %d, %d values>' % (typ, count)
        return '%s ... (%d values)' % (values, count) if count > shown else values

    def jpeg_frame(self, offset):
        data = self.data
        if data[offset:offset + 2] != b'\xff\xd8':
            return 'no JPEG start of image: %r' % bytes(data[offset:offset + 4])
        pos = offset + 2
        while pos + 10 <= len(data) and data[pos] == 0xFF:
            marker = data[pos + 1]
            if marker == 0xFF:  # fill byte
                pos += 1
                continue
            length = struct.unpack_from('>H', data, pos + 2)[0]
            # 0xC4, 0xC8 and 0xCC share the SOF range but are DHT, JPG and DAC
            if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
                precision, height, width, components = struct.unpack_from('>BHHB', data, pos + 4)
                return 'SOF%d, %d-bit, %dx%d, %d components' % (marker - 0xC0, precision, width, height, components)
            if marker == 0xDA:
                break
            pos += 2 + length
        return 'no frame header'

    def opcode_names(self, offset):
        # Opcode lists are big-endian whatever the file's byte order
        count = struct.unpack_from('>I', self.data, offset)[0]
        pos = offset + 4
        names = []
        for _ in range(count):
            opcode, _version, _flags, length = struct.unpack_from('>IIII', self.data, pos)
            names.append(OPCODE_NAMES.get(opcode, str(opcode)))
            pos += 16 + length
        return names

    def print_ifd(self, offset, title, depth=0, names=NAMES):
        """Returns the next IFD's offset, 0 at the end of the chain"""
        if offset in self.seen or offset == 0:
            return 0
        self.seen.add(offset)
        indent = '  ' * depth
        count = self.unpack('H', offset)[0]
        print('%s== %s at %d, %d entries' % (indent, title, offset, count))
        firsts = {}  # integer tags' first values: values() truncates to max_values
        sub_ifds = []
        for i in range(count):
            entry = offset + 2 + 12 * i
            tag, typ, n = self.unpack('HHI', entry)
            size = TYPE_SIZES.get(typ, 1) * n
            value_offset = entry + 8 if size <= 4 else self.unpack('I', entry + 8)[0]
            name = names.get(tag, str(tag))
            if value_offset + size > len(self.data):
                print('%s  %s: <past the end of the file>' % (indent, name))
                continue
            if tag in (51008, 51009, 51022):
                print('%s  %s: %s' % (indent, name, self.opcode_names(value_offset)))
                continue
            integer_format = TYPE_FORMATS.get(typ) if typ in (1, 3, 4, 8, 9, 13) else None
            if integer_format and n:
                firsts[tag] = self.unpack(integer_format, value_offset)[0]
            if names is NAMES and tag in SUB_IFD_TAGS and integer_format:
                sub_ifds += [(sub, name) for sub in self.unpack(integer_format * n, value_offset)]
            if tag in OFFSET_TAGS and integer_format:
                print('%s  %s: %d, first %s' % (indent, name, n, list(self.unpack(integer_format * min(n, 2), value_offset))))
                continue
            known = {259: COMPRESSION_NAMES, 262: PHOTOMETRIC_NAMES}.get(tag, {}) if names is NAMES else {}
            label = ' (%s)' % known[firsts[tag]] if firsts.get(tag) in known else ''
            print('%s  %s: %s%s' % (indent, name, self.values(typ, n, value_offset), label))

        first_data = firsts.get(324) or firsts.get(273)
        if firsts.get(259) in (6, 7, 34892) and first_data:
            print('%s  first strip or tile: %s' % (indent, self.jpeg_frame(first_data)))
        if 513 in firsts:
            print('%s  JPEG at JPEGOffset: %s' % (indent, self.jpeg_frame(firsts[513])))

        for sub, name in sub_ifds:
            self.print_ifd(sub, name, depth + 1, GPS_NAMES if name == 'GPSIFD' else NAMES)
        return self.unpack('I', offset + 2 + 12 * count)[0]

    def print_all(self):
        offset = self.unpack('I', 4)[0]
        index = 0
        while offset:
            offset = self.print_ifd(offset, 'IFD%d' % index)
            index += 1


def main():
    parser = argparse.ArgumentParser(description='Prints the TIFF tag structure of TIFF-based camera raws.')
    parser.add_argument('files', nargs='+')
    parser.add_argument('--max-values', type=int, default=16, help='array values shown per tag (default 16)')
    args = parser.parse_args()

    sys.stdout.reconfigure(encoding='utf-8')
    failed = False
    for path in args.files:
        print('### %s' % path)
        try:
            with open(path, 'rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
                TiffFile(data, args.max_values).print_all()
        except (OSError, ValueError, struct.error) as error:
            print('error: %s' % error)
            failed = True
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
