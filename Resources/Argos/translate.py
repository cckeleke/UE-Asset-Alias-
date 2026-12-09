"""Translate short asset labels from local Argos models using their native engines."""
import json
import shutil
import sys
import tempfile
from pathlib import Path, PurePosixPath
from zipfile import ZipFile


def install_model(archive, destination, source, target):
    with ZipFile(archive) as package:
        metadata_files = [entry for entry in package.namelist()
                          if entry.endswith('/metadata.json') and entry.count('/') == 1]
        if len(metadata_files) != 1:
            return False
        with package.open(metadata_files[0]) as settings:
            metadata = json.load(settings)
        if metadata.get('from_code') != source or metadata.get('to_code') != target:
            return False
        root = metadata_files[0].split('/')[0]
        with tempfile.TemporaryDirectory(dir=destination.parent) as stage:
            stage = Path(stage)
            for entry in package.infolist():
                relative = PurePosixPath(entry.filename)
                if relative.as_posix().rstrip('/') == root:
                    continue
                if (not relative.parts or relative.parts[0] != root
                        or '..' in relative.parts or '\\' in entry.filename
                        or ':' in entry.filename):
                    raise ValueError('Invalid path in Argos package')
                output = stage.joinpath(*relative.parts[1:]).resolve()
                if not output.is_relative_to(stage.resolve()):
                    raise ValueError('Invalid path in Argos package')
                if entry.is_dir():
                    output.mkdir(parents=True, exist_ok=True)
                else:
                    output.parent.mkdir(parents=True, exist_ok=True)
                    with package.open(entry) as data, output.open('wb') as file:
                        shutil.copyfileobj(data, file)
            if not (stage / 'model/model.bin').is_file() or not (stage / 'sentencepiece.model').is_file():
                raise ValueError('Argos package lacks a CTranslate2 model or SentencePiece tokenizer')
            try:
                stage.rename(destination)
            except OSError:
                if not destination.is_dir():
                    raise
        return True


def translate(request, store):
    if 'archive' in request:
        archive = Path(request['archive'])
        installed = store / 'Installed'
        installed.mkdir(parents=True, exist_ok=True)
        pairs = [('en', 'zh'), ('zh', 'en')]
        if archive.suffix.lower() == '.zip':
            direction = request.get('direction')
            selected = [pair for pair in pairs if direction in ('both', '-'.join(pair))]
            if not selected:
                raise ValueError('Select a model direction')
            with ZipFile(archive) as bundle:
                packages = {}
                for source, target in selected:
                    pattern = f'translate-{source}_{target}-*.argosmodel'
                    matches = [entry for entry in bundle.infolist()
                               if not entry.is_dir() and PurePosixPath(entry.filename).match(pattern)]
                    if len(matches) != 1:
                        raise ValueError(f'Expected one {source} → {target} model in the ZIP')
                    packages[source, target] = matches[0]
                with tempfile.TemporaryDirectory(dir=store) as stage:
                    package = Path(stage) / 'model.argosmodel'
                    for (source, target), entry in packages.items():
                        with bundle.open(entry) as data, package.open('wb') as output:
                            shutil.copyfileobj(data, output)
                        if not install_model(package, installed / f'{source}-{target}', source, target):
                            raise ValueError(f'Invalid {source} → {target} model metadata')
            return {'translations': []}
        for source, target in pairs:
            destination = installed / f'{source}-{target}'
            if install_model(archive, destination, source, target):
                return {'translations': []}
        raise ValueError('Unsupported Argos model language pair (expected en/zh)')
    source, target = request['source'], request['target']
    if (source, target) not in [('zh', 'en'), ('en', 'zh')]:
        raise ValueError('Unsupported language pair')
    installed = store / 'Installed'
    installed.mkdir(parents=True, exist_ok=True)
    model = installed / f'{source}-{target}'
    if not model.is_dir():
        errors = []
        for package in sorted((store / 'Packages').glob('*.argosmodel')):
            try:
                if install_model(package, model, source, target):
                    break
            except (OSError, ValueError) as error:
                errors.append(f'{package.name}: {error}')
        if not model.is_dir():
            detail = '; '.join(errors)
            raise ValueError(f'Missing {source} → {target} Argos model in {store / "Packages"}. {detail}')

    # Asset names are short labels, so run the packaged model directly without a
    # sentence-boundary model, language downloader or Argos package index.
    import ctranslate2
    import sentencepiece

    metadata = json.loads((model / 'metadata.json').read_text(encoding='utf-8'))
    tokenizer = sentencepiece.SentencePieceProcessor(model_file=str(model / 'sentencepiece.model'))
    engine = ctranslate2.Translator(str(model / 'model'), device='cpu', inter_threads=1, intra_threads=2)
    tokens = [tokenizer.encode(text, out_type=str) for text in request['texts']]
    prefix = metadata.get('target_prefix', '')
    results = engine.translate_batch(tokens, target_prefix=[[prefix]] * len(tokens) if prefix else None,
                                     max_batch_size=32,
                                     replace_unknowns=True, beam_size=4, length_penalty=0.2)
    translations = []
    for result in results:
        output = result.hypotheses[0]
        if prefix and output and output[0] == prefix:
            output = output[1:]
        words = []
        for token in output:
            if token.startswith("▁"):
                words.append(" " + token[1:])
            elif words:
                words[-1] += token
            else:
                words.append(token)
        translations.append("".join(words).strip())
    return {'translations': translations}


if __name__ == '__main__':
    store, request_file, result_file = map(Path, sys.argv[1:])
    try:
        response = translate(json.loads(request_file.read_text(encoding='utf-8-sig')), store)
    except Exception as error:
        response = {'error': str(error)}
    result_file.write_text(json.dumps(response, ensure_ascii=False), encoding='utf-8')
