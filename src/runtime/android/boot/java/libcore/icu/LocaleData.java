package libcore.icu;

import java.text.DateFormat;
import java.util.HashMap;
import java.util.Locale;

/**
 * HydrogenVM's own, not Android's: how the languages of the phones of that time write dates and numbers. Android reads it
 * out of the ICU library's files. A language that isn't here has English names.
 */
public final class LocaleData {
    private static final HashMap<String, LocaleData> cache = new HashMap<String, LocaleData>();

    public Integer firstDayOfWeek, minimalDaysInFirstWeek;
    public String[] amPm, eras;
    public String[] longMonthNames, shortMonthNames, longStandAloneMonthNames, shortStandAloneMonthNames;
    public String[] longWeekdayNames, shortWeekdayNames, longStandAloneWeekdayNames, shortStandAloneWeekdayNames;
    public String fullTimeFormat, longTimeFormat, mediumTimeFormat, shortTimeFormat;
    public String fullDateFormat, longDateFormat, mediumDateFormat, shortDateFormat;
    public char zeroDigit = '0', decimalSeparator = '.', groupingSeparator = ',', patternSeparator = ';', percent = '%', perMill = '\u2030',
            monetarySeparator = '.', minusSign = '-';
    public String exponentSeparator = "E", infinity = "\u221e", NaN = "NaN";
    public String currencySymbol = "\u00a4", internationalCurrencySymbol = "XXX";
    public String numberPattern = "#,##0.###", integerPattern = "#,##0", currencyPattern = "\u00a4#,##0.00;(\u00a4#,##0.00)", percentPattern = "#,##0%";

    // Months, short months, days from Sunday, short days, before and after noon, eras.
    private static final String[] EN = {
        "January,February,March,April,May,June,July,August,September,October,November,December", "Jan,Feb,Mar,Apr,May,Jun,Jul,Aug,Sep,Oct,Nov,Dec",
        "Sunday,Monday,Tuesday,Wednesday,Thursday,Friday,Saturday", "Sun,Mon,Tue,Wed,Thu,Fri,Sat", "AM,PM", "BC,AD"};

    private static String[] names(String language) {
        switch (language) {
            case "de": return new String[] {
                "Januar,Februar,März,April,Mai,Juni,Juli,August,September,Oktober,November,Dezember", "Jan,Feb,Mär,Apr,Mai,Jun,Jul,Aug,Sep,Okt,Nov,Dez",
                "Sonntag,Montag,Dienstag,Mittwoch,Donnerstag,Freitag,Samstag", "So.,Mo.,Di.,Mi.,Do.,Fr.,Sa.", "vorm.,nachm.", "v. Chr.,n. Chr."};
            case "fr": return new String[] {
                "janvier,février,mars,avril,mai,juin,juillet,août,septembre,octobre,novembre,décembre", "janv.,févr.,mars,avr.,mai,juin,juil.,août,sept.,oct.,nov.,déc.",
                "dimanche,lundi,mardi,mercredi,jeudi,vendredi,samedi", "dim.,lun.,mar.,mer.,jeu.,ven.,sam.", "AM,PM", "av. J.-C.,ap. J.-C."};
            case "es": return new String[] {
                "enero,febrero,marzo,abril,mayo,junio,julio,agosto,septiembre,octubre,noviembre,diciembre", "ene,feb,mar,abr,may,jun,jul,ago,sep,oct,nov,dic",
                "domingo,lunes,martes,miércoles,jueves,viernes,sábado", "dom,lun,mar,mié,jue,vie,sáb", "a.m.,p.m.", "a.C.,d.C."};
            case "it": return new String[] {
                "gennaio,febbraio,marzo,aprile,maggio,giugno,luglio,agosto,settembre,ottobre,novembre,dicembre", "gen,feb,mar,apr,mag,giu,lug,ago,set,ott,nov,dic",
                "domenica,lunedì,martedì,mercoledì,giovedì,venerdì,sabato", "dom,lun,mar,mer,gio,ven,sab", "m.,p.", "a.C.,d.C."};
            case "pt": return new String[] {
                "janeiro,fevereiro,março,abril,maio,junho,julho,agosto,setembro,outubro,novembro,dezembro", "jan,fev,mar,abr,mai,jun,jul,ago,set,out,nov,dez",
                "domingo,segunda-feira,terça-feira,quarta-feira,quinta-feira,sexta-feira,sábado", "dom,seg,ter,qua,qui,sex,sáb", "AM,PM", "a.C.,d.C."};
            case "nl": return new String[] {
                "januari,februari,maart,april,mei,juni,juli,augustus,september,oktober,november,december", "jan.,feb.,mrt.,apr.,mei,jun.,jul.,aug.,sep.,okt.,nov.,dec.",
                "zondag,maandag,dinsdag,woensdag,donderdag,vrijdag,zaterdag", "zo,ma,di,wo,do,vr,za", "AM,PM", "v. Chr.,n. Chr."};
            case "sv": return new String[] {
                "januari,februari,mars,april,maj,juni,juli,augusti,september,oktober,november,december", "jan,feb,mar,apr,maj,jun,jul,aug,sep,okt,nov,dec",
                "söndag,måndag,tisdag,onsdag,torsdag,fredag,lördag", "sön,mån,tis,ons,tors,fre,lör", "fm,em", "f.Kr.,e.Kr."};
            case "da": return new String[] {
                "januar,februar,marts,april,maj,juni,juli,august,september,oktober,november,december", "jan.,feb.,mar.,apr.,maj,jun.,jul.,aug.,sep.,okt.,nov.,dec.",
                "søndag,mandag,tirsdag,onsdag,torsdag,fredag,lørdag", "søn,man,tir,ons,tor,fre,lør", "f.m.,e.m.", "f.Kr.,e.Kr."};
            case "pl": return new String[] {
                "stycznia,lutego,marca,kwietnia,maja,czerwca,lipca,sierpnia,września,października,listopada,grudnia", "sty,lut,mar,kwi,maj,cze,lip,sie,wrz,paź,lis,gru",
                "niedziela,poniedziałek,wtorek,środa,czwartek,piątek,sobota", "niedz.,pon.,wt.,śr.,czw.,pt.,sob.", "AM,PM", "p.n.e.,n.e.",
                "styczeń,luty,marzec,kwiecień,maj,czerwiec,lipiec,sierpień,wrzesień,październik,listopad,grudzień", "sty,lut,mar,kwi,maj,cze,lip,sie,wrz,paź,lis,gru"};
            case "tr": return new String[] {
                "Ocak,Şubat,Mart,Nisan,Mayıs,Haziran,Temmuz,Ağustos,Eylül,Ekim,Kasım,Aralık", "Oca,Şub,Mar,Nis,May,Haz,Tem,Ağu,Eyl,Eki,Kas,Ara",
                "Pazar,Pazartesi,Salı,Çarşamba,Perşembe,Cuma,Cumartesi", "Paz,Pzt,Sal,Çar,Per,Cum,Cmt", "AM,PM", "MÖ,MS"};
            case "ru": return new String[] {
                "января,февраля,марта,апреля,мая,июня,июля,августа,сентября,октября,ноября,декабря", "янв.,февр.,марта,апр.,мая,июня,июля,авг.,сент.,окт.,нояб.,дек.",
                "воскресенье,понедельник,вторник,среда,четверг,пятница,суббота", "Вс,Пн,Вт,Ср,Чт,Пт,Сб", "AM,PM", "до н.э.,н.э.",
                "Январь,Февраль,Март,Апрель,Май,Июнь,Июль,Август,Сентябрь,Октябрь,Ноябрь,Декабрь", "Янв.,Февр.,Март,Апр.,Май,Июнь,Июль,Авг.,Сент.,Окт.,Нояб.,Дек."};
            case "ja": return new String[] {
                months("月"), months("月"), "日曜日,月曜日,火曜日,水曜日,木曜日,金曜日,土曜日", "日,月,火,水,木,金,土", "午前,午後", "紀元前,西暦"};
            case "ko": return new String[] {
                months("월"), months("월"), "일요일,월요일,화요일,수요일,목요일,금요일,토요일", "일,월,화,수,목,금,토", "오전,오후", "기원전,서기"};
            case "zh": return new String[] {
                months("月"), months("月"), "星期日,星期一,星期二,星期三,星期四,星期五,星期六", "周日,周一,周二,周三,周四,周五,周六", "上午,下午", "公元前,公元",
                "一月,二月,三月,四月,五月,六月,七月,八月,九月,十月,十一月,十二月", months("月")};
            default: return EN;
        }
    }

    private static String months(String word) {
        final StringBuilder out = new StringBuilder();
        for (int i = 1; i <= 12; i++) out.append(i == 1 ? "" : ",").append(i).append(word);
        return out.toString();
    }

    private static String[] split(String names) { return names.split(","); }

    private static String[] days(String names) { return split("," + names); }   // Calendar.SUNDAY is 1

    private void dates(String full, String longOne, String medium, String shortOne) {
        fullDateFormat = full;
        longDateFormat = longOne;
        mediumDateFormat = medium;
        shortDateFormat = shortOne;
    }

    private void times(String medium, String shortOne) {
        fullTimeFormat = medium + " zzzz";
        longTimeFormat = medium + " z";
        mediumTimeFormat = medium;
        shortTimeFormat = shortOne;
    }

    private void numbers(char point, char group, String money) {
        decimalSeparator = monetarySeparator = point;
        groupingSeparator = group;
        currencyPattern = money;
    }

    private static boolean in(String list, String country) { return !country.isEmpty() && list.contains(country); }

    private static final String AFTER = "#,##0.00\u00a0\u00a4", BEFORE = "\u00a4#,##0.00", SPACED = "\u00a4\u00a0#,##0.00";

    final Locale locale;

    private LocaleData(Locale locale) {
        this.locale = locale;
        final String language = locale.getLanguage(), country = locale.getCountry();
        final String[] names = names(language);
        longMonthNames = split(names[0]);
        shortMonthNames = split(names[1]);
        longWeekdayNames = longStandAloneWeekdayNames = days(names[2]);
        shortWeekdayNames = shortStandAloneWeekdayNames = days(names[3]);
        amPm = split(names[4]);
        eras = split(names[5]);
        longStandAloneMonthNames = names.length > 6 ? split(names[6]) : longMonthNames;
        shortStandAloneMonthNames = names.length > 7 ? split(names[7]) : shortMonthNames;

        times("HH:mm:ss", "HH:mm");
        switch (language) {
            case "en":
                if (in("GB IE AU NZ ZA IN", country)) dates("EEEE, d MMMM y", "d MMMM y", "d MMM y", country.equals("AU") || country.equals("NZ") ? "d/MM/yy" : "dd/MM/yyyy");
                else dates("EEEE, MMMM d, y", "MMMM d, y", "MMM d, y", "M/d/yy");
                if (!in("GB IE", country)) times("h:mm:ss a", "h:mm a");
                if (in("GB IE AU NZ ZA", country)) currencyPattern = BEFORE;
                break;
            case "de":
                dates("EEEE, d. MMMM y", "d. MMMM y", "dd.MM.yyyy", "dd.MM.yy");
                if (in("CH LI", country)) numbers('.', '\'', "\u00a4\u00a0#,##0.00;\u00a4-#,##0.00");
                else numbers(',', '.', country.equals("AT") ? SPACED : AFTER);
                percentPattern = "#,##0\u00a0%";
                break;
            case "fr":
                dates("EEEE d MMMM y", "d MMMM y", "d MMM y", country.equals("CA") ? "yy-MM-dd" : country.equals("CH") ? "dd.MM.yy" : "dd/MM/yy");
                if (country.equals("CH")) numbers('.', '\'', SPACED);
                else numbers(',', '\u00a0', AFTER);
                percentPattern = "#,##0\u00a0%";
                break;
            case "es":
                dates("EEEE, d 'de' MMMM 'de' y", "d 'de' MMMM 'de' y", "dd/MM/yyyy", "dd/MM/yy");
                if (in("MX US PR GT HN NI PA PE SV", country)) numbers('.', ',', BEFORE);
                else numbers(',', '.', country.isEmpty() || country.equals("ES") ? AFTER : BEFORE);
                break;
            case "it":
                dates("EEEE d MMMM y", "d MMMM y", "dd/MMM/y", "dd/MM/yy");
                numbers(',', '.', SPACED);
                break;
            case "pt":
                dates("EEEE, d 'de' MMMM 'de' y", "d 'de' MMMM 'de' y", "dd/MM/yyyy", "dd/MM/yy");
                numbers(',', '.', country.equals("PT") ? AFTER : "\u00a4#,##0.00;(\u00a4#,##0.00)");
                break;
            case "nl":
                dates("EEEE d MMMM y", "d MMMM y", "d MMM y", "dd-MM-yy");
                numbers(',', '.', "\u00a4\u00a0#,##0.00;\u00a4\u00a0#,##0.00-");
                break;
            case "sv":
                dates("EEEE'en' 'den' d:'e' MMMM y", "d MMMM y", "d MMM y", "yyyy-MM-dd");
                numbers(',', '\u00a0', AFTER);
                percentPattern = "#,##0\u00a0%";
                break;
            case "da":
                dates("EEEE 'den' d. MMMM y", "d. MMM y", "dd/MM/yyyy", "dd/MM/yy");
                times("HH.mm.ss", "HH.mm");
                numbers(',', '.', AFTER);
                percentPattern = "#,##0\u00a0%";
                break;
            case "pl":
                dates("EEEE, d MMMM y", "d MMMM y", "d MMM y", "dd.MM.yyyy");
                numbers(',', '\u00a0', AFTER);
                break;
            case "tr":
                dates("d MMMM y EEEE", "d MMMM y", "d MMM y", "dd MM yyyy");
                numbers(',', '.', AFTER);
                percentPattern = "'%'#,##0";
                break;
            case "ru":
                dates("EEEE, d MMMM y 'г'.", "d MMMM y 'г'.", "dd.MM.yyyy", "dd.MM.yy");
                times("H:mm:ss", "H:mm");
                numbers(',', '\u00a0', AFTER);
                percentPattern = "#,##0\u00a0%";
                break;
            case "ja":
                dates("y年M月d日EEEE", "y年M月d日", "yyyy/MM/dd", "yy/MM/dd");
                times("H:mm:ss", "H:mm");
                fullTimeFormat = "H時mm分ss秒 zzzz";
                currencyPattern = BEFORE;
                break;
            case "ko":
                dates("y년 M월 d일 EEEE", "y년 M월 d일", "yyyy. M. d.", "yy. M. d.");
                times("a h:mm:ss", "a h:mm");
                fullTimeFormat = "a hh시 mm분 ss초 zzzz";
                longTimeFormat = "a hh시 mm분 ss초 z";
                currencyPattern = BEFORE;
                break;
            case "zh":
                if (in("TW HK MO", country)) {
                    dates("y年M月d日EEEE", "y年M月d日", "yyyy/M/d", "y/M/d");
                    shortWeekdayNames = shortStandAloneWeekdayNames = days("週日,週一,週二,週三,週四,週五,週六");
                    times("ah:mm:ss", "ah:mm");
                } else {
                    dates("y年M月d日EEEE", "y年M月d日", "yyyy-M-d", "yy-M-d");
                    times("ah:mm:ss", "ah:mm");
                    fullTimeFormat = "zzzzah时mm分ss秒";
                    longTimeFormat = "zah时mm分ss秒";
                }
                currencyPattern = BEFORE;
                break;
            default:
                dates("EEEE, y MMMM dd", "y MMMM d", "y MMM d", "yyyy-MM-dd");
                currencyPattern = SPACED;
        }

        final boolean sunday = country.isEmpty() ? in("en ja ko zh pt he iw", language)
                : in("US CA MX BR JP KR TW HK MO CN IN IL ZA AU SG PH TH ID CO PE VE AR CL GT HN NI SV PR JM ZW PK", country);
        firstDayOfWeek = sunday ? 1 : 2;
        minimalDaysInFirstWeek = in("AT BE CH CZ DE DK ES FI FR GB GR HU IE IS IT LI LU NL NO PL PT SE SK", country) ? 4 : 1;
        final String code = ICU.getCurrencyCode(country);
        if (code != null) {
            internationalCurrencySymbol = code;
            currencySymbol = ICU.getCurrencySymbol(locale.toString(), code);
        }
    }

    public static LocaleData get(Locale locale) {
        if (locale == null) locale = Locale.getDefault();
        final String name = locale.toString();
        synchronized (cache) {
            LocaleData data = cache.get(name);
            if (data == null) cache.put(name, data = new LocaleData(locale));
            return data;
        }
    }

    static Locale[] known() {
        final String[] names = ("en,en_US,en_GB,en_AU,en_CA,en_NZ,en_IE,en_IN,en_ZA,de,de_DE,de_AT,de_CH,fr,fr_FR,fr_CA,fr_CH,fr_BE,es,es_ES,es_US,es_MX,"
                + "it,it_IT,it_CH,pt,pt_BR,pt_PT,nl,nl_NL,nl_BE,sv,sv_SE,da,da_DK,pl,pl_PL,tr,tr_TR,ru,ru_RU,ja,ja_JP,ko,ko_KR,zh,zh_CN,zh_TW,zh_HK").split(",");
        final Locale[] all = new Locale[names.length];
        for (int i = 0; i < all.length; i++) all[i] = names[i].length() == 2 ? new Locale(names[i], "") : new Locale(names[i].substring(0, 2), names[i].substring(3));
        return all;
    }

    public String getDateFormat(int style) {
        switch (style) {
            case DateFormat.SHORT: return shortDateFormat;
            case DateFormat.MEDIUM: return mediumDateFormat;
            case DateFormat.LONG: return longDateFormat;
            case DateFormat.FULL: return fullDateFormat;
        }
        throw new AssertionError();
    }

    public String getTimeFormat(int style) {
        switch (style) {
            case DateFormat.SHORT: return shortTimeFormat;
            case DateFormat.MEDIUM: return mediumTimeFormat;
            case DateFormat.LONG: return longTimeFormat;
            case DateFormat.FULL: return fullTimeFormat;
        }
        throw new AssertionError();
    }
}
