// main/stations.c - see stations.h.
#include "stations.h"

const station_t STATIONS[] = {
    { "IC之音竹科廣播", "新竹", "http://n01a-eu.rcs.revma.com/7mnq8rt7k5zuv", STATION_CODEC_AAC },
    { "新竹之音", "新竹", "http://test.taiwan-radio.tw:8000/HC.FM97.9", STATION_CODEC_MP3 },
    { "竹塹廣播", "新竹", "http://211.72.230.118:8081/", STATION_CODEC_MP3 },
    { "中廣新聞網", "新聞", "http://n03.rcs.revma.com/78fm9wyy2tzuv", STATION_CODEC_AAC },
    { "九八新聞台", "新聞", "http://n17a-eu.rcs.revma.com/pntx1639ntzuv", STATION_CODEC_AAC },
    { "中廣流行網", "音樂", "http://n03.rcs.revma.com/aw9uqyxy2tzuv", STATION_CODEC_AAC },
    { "飛碟電台", "綜合", "http://n10.rcs.revma.com/em90w4aeewzuv", STATION_CODEC_AAC },
    { "ICRT", "英語", "http://n27a-eu.rcs.revma.com/nkdfurztxp3vv", STATION_CODEC_AAC },
    { "講客廣播電臺", "客家", "http://n08.rcs.revma.com/akqrbx94gbkvv", STATION_CODEC_AAC },
    { "寶島客家廣播", "客家", "http://taiwan-radio.tw:8000/TP.FM93.7", STATION_CODEC_MP3 },
    { "苗栗客家文化", "客家", "http://test.taiwan-radio.tw:8000/ML.FM91.7", STATION_CODEC_MP3 },
    { "新客家廣播", "客家", "http://live.fm935newhakka.com.tw:5006/live", STATION_CODEC_MP3 },
};

const size_t STATION_COUNT = sizeof(STATIONS) / sizeof(STATIONS[0]);

size_t station_wrap(int index) {
    const int n = (int)STATION_COUNT;
    int r = index % n;
    if (r < 0) r += n;
    return (size_t)r;
}

size_t station_sanitize(uint32_t stored) {
    return stored < STATION_COUNT ? (size_t)stored : STATION_DEFAULT;
}
