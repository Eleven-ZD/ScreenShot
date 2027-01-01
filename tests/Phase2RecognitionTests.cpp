#include "Phase2TestKit.h"
#include "recognition/RecognitionService.h"
#include <ZXing/BitMatrix.h>
#include <ZXing/MultiFormatWriter.h>

#include <algorithm>

using namespace screenshot;
namespace phase2 {
namespace {

void RecognitionCancelled() {
    std::stop_source stop;
    stop.request_stop();
    const auto result = Recognize({1,1,RecognitionKind::Text,Solid(16,16,{255,255,255,255})}, stop.get_token());
    Check(std::get<Failure>(result).code == E_ABORT, "cancelled work recognized data");
}

CpuImage MakeText(std::wstring_view first, std::wstring_view second = {}) {
    constexpr int w=800, h=160;
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth=w; info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    const auto dc=CreateCompatibleDC(nullptr);
    void* bytes{};
    const auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bytes,nullptr,0);
    Check(dc && bitmap,"allocate synthetic OCR page");
    const auto oldBitmap=SelectObject(dc,bitmap);
    PatBlt(dc,0,0,w,h,WHITENESS);
    const auto font=CreateFontW(-50,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei");
    const auto oldFont=SelectObject(dc,font);
    SetBkColor(dc,RGB(255,255,255)); SetTextColor(dc,RGB(0,0,0));
    TextOutW(dc, 18, second.empty() ? 43 : 12, first.data(), static_cast<int>(first.size()));
    if (!second.empty()) TextOutW(dc, 18, 82, second.data(), static_cast<int>(second.size()));
    GdiFlush();
    auto image=CpuImage::Allocate(w,h);
    std::memcpy(image.bytes.data(),bytes,image.bytes.size());
    for (size_t i=3;i<image.bytes.size();i+=4) image.bytes[i]=std::byte{255};
    SelectObject(dc,oldFont); SelectObject(dc,oldBitmap);
    DeleteObject(font); DeleteObject(bitmap); DeleteDC(dc);
    return image;
}

void OcrFixture() {
    auto result=Recognize({3,4,RecognitionKind::Text,MakeText(L"HELLO SCREEN 123  中文截图")},{});
    if (const auto* error=std::get_if<Failure>(&result)) throw std::runtime_error(winrt::to_string(winrt::hstring(error->message)));
    const auto& recognized=std::get<RecognitionResult>(result);
    Check(recognized.text.find(L"HELLO")!=std::wstring::npos &&
          recognized.text.find(L"中文")!=std::wstring::npos && !recognized.locations.empty(),"bilingual OCR fixture");
    for (const auto& word : recognized.locations) {
        Check(!word.bounds.Empty() && Intersect(word.bounds,{0,0,800,160})==word.bounds,"OCR position moved outside crop");
    }
}

void OcrMultilineFixture() {
    const auto result = Recognize({3, 5, RecognitionKind::Text, MakeText(L"HELLO SCREEN 123", L"SECOND LINE 456")}, {});
    const auto* recognized = std::get_if<RecognitionResult>(&result);
    Check(recognized != nullptr, "recognize a wide crop containing two lines");
    const auto& words = recognized->locations;
    const auto first = std::ranges::find(words, std::wstring_view{L"HELLO"}, &RecognizedWord::text);
    const auto second = std::ranges::find(words, std::wstring_view{L"SECOND"}, &RecognizedWord::text);
    Check(first != words.end() && second != words.end() && first->line < second->line,
          "wide OCR crop should preserve both lines in order");
}

void OcrMissingData() {
    TemporaryDirectory dir;
    const auto result=Recognize({1,2,RecognitionKind::Text,Solid(16,16,{255,255,255,255})},{},dir.path);
    Check(std::get<Failure>(result).code==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),"missing traineddata error");
}

void QrRoundTrip() {
    const std::wstring text=L"合成 QR 234";
    const auto code=ZXing::MultiFormatWriter(ZXing::BarcodeFormat::QRCode).setEncoding(ZXing::CharacterSet::UTF8)
        .setMargin(4).encode(text,210,210);
    auto image=Solid(code.width(),code.height(),{255,255,255,255});
    for (int y=0;y<code.height();++y) for (int x=0;x<code.width();++x) {
        if (code.get(x,y)) Put(image,x,y,{0,0,0,255});
    }
    const auto result=Recognize({1,2,RecognitionKind::Qr,std::move(image)},{});
    Check(std::get<RecognitionResult>(result).text==text,"QR text round trip");
    const auto empty=Recognize({1,3,RecognitionKind::Qr,Solid(16,16,{255,255,255,255})},{});
    Check(std::get<RecognitionResult>(empty).text.empty(),"plain raster yields no QR");
}

}
void AddRecognitionTests(std::vector<Test>& out) {
    out.push_back({"RecognitionCancelled",RecognitionCancelled});
    out.insert(out.end(),{{"OcrFixture",OcrFixture},{"OcrMultilineFixture",OcrMultilineFixture},
                         {"OcrMissingData",OcrMissingData},{"QrRoundTrip",QrRoundTrip}});
}
}
