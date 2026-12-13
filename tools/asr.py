import sys,json,sherpa_onnx,soundfile as sf,numpy as np
M='/home/claude/asr/'
def sense():
    d=M+'sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17/'
    return sherpa_onnx.OfflineRecognizer.from_sense_voice(model=d+'model.int8.onnx',tokens=d+'tokens.txt',language='ja',use_itn=True,num_threads=2)
def whisper():
    d=M+'sherpa-onnx-whisper-medium/'
    return sherpa_onnx.OfflineRecognizer.from_whisper(encoder=d+'medium-encoder.int8.onnx',decoder=d+'medium-decoder.int8.onnx',tokens=d+'medium-tokens.txt',language='ja',task='transcribe',num_threads=2)
def load(p):
    a,sr=sf.read(p,dtype='float32')
    if a.ndim>1: a=a.mean(1)
    if sr!=16000:
        n=int(len(a)*16000/sr); a=np.interp(np.linspace(0,len(a)-1,n),np.arange(len(a)),a).astype('float32')
    return a
def run(rec,paths):
    out={}
    for p in paths:
        s=rec.create_stream(); s.accept_waveform(16000,load(p)); rec.decode_stream(s); out[p]=s.result.text
    return out
if __name__=='__main__':
    rec=sense() if sys.argv[1]=='sense' else whisper()
    for p,t in run(rec,sys.argv[2:]).items(): print(p,'|',t)
