#include "models/identities.h"

#include "gsc/parse.h"

#include <set>

namespace w2b::models
{
    namespace
    {
        constexpr int LAST_ARGUMENT = -1;

        // the tag argument of the calls that take one. playfxontag's and playviewmodelfx's tag is their last
        // argument on both sides: a client script passes its localClientNum first (playfxontag( localClientNum,
        // fx, entity, tag ), Kino's zombie_theater_fx.csc). BO2's _zm_net::network_safe_play_fx_on_tag( id, max, fx,
        // entity, tag ), which the generated dog and quad scripts call, also takes it last
        constexpr std::pair<std::string_view, int> tagArguments[] = {
            {"gettagorigin", 0}, {"gettagangles", 0}, {"hidepart", 0}, {"showpart", 0},
            {"attach", 1}, {"detach", 1}, {"linkto", 1}, {"linktoblendtotag", 1},
            {"playfxontag", LAST_ARGUMENT}, {"waw_gettagorigin", 0}, {"waw_gettagangles", 0},
            {"waw_attach", 1}, {"waw_detach", 1}, {"waw_linkto", 1}, {"waw_playfxontag", LAST_ARGUMENT},
            {"playviewmodelfx", LAST_ARGUMENT}, {"network_safe_play_fx_on_tag", LAST_ARGUMENT}
        };

        // the token ranges [first, end) of a call's top-level arguments; open is the index of its "("
        std::vector<std::pair<std::size_t, std::size_t>> ArgumentRanges(const std::vector<gsc::Token>& tokens, const std::size_t open)
        {
            std::vector<std::pair<std::size_t, std::size_t>> ranges;
            if (open >= tokens.size() || tokens[open].text != "(")
                return ranges;
            std::size_t start = open + 1;
            int depth = 0;
            for (std::size_t i = open + 1; i < tokens.size(); ++i)
            {
                const auto& value = tokens[i].text;
                if ((value == ")" || value == ",") && depth == 0)
                {
                    if (i > start)
                        ranges.emplace_back(start, i);
                    if (value == ")")
                        break;
                    start = i + 1;
                }
                else if (value == "(" || value == "[" || value == "{")
                    ++depth;
                else if (value == ")" || value == "]" || value == "}")
                    --depth;
            }
            return ranges;
        }

        void MarkTagArguments(const std::vector<gsc::Token>& tokens, std::vector<bool>& tags)
        {
            for (const auto& ref : gsc::References(tokens))
            {
                if (ref.pointer)
                    continue;
                const auto name = gsc::Lower(ref.name);
                const auto call = std::ranges::find(tagArguments, name, &std::pair<std::string_view, int>::first);
                if (call == std::end(tagArguments))
                    continue;
                const auto ranges = ArgumentRanges(tokens, ref.index + 1);
                const auto argument = call->second == LAST_ARGUMENT ? static_cast<int>(ranges.size()) - 1 : call->second;
                if (argument < 0 || argument >= static_cast<int>(ranges.size()))
                    continue;
                const auto [first, end] = ranges[static_cast<std::size_t>(argument)];
                for (std::size_t i = first; i < end; ++i)
                    tags[i] = true;
            }
        }

        // the model argument of the model calls: where a name both a weapon and a model is the model
        constexpr std::pair<std::string_view, int> modelArguments[] = {
            {"precachemodel", 0}, {"setmodel", 0}, {"setviewmodel", 0}, {"attach", 0}, {"detach", 0},
            {"waw_precachemodel", 0}, {"waw_setmodel", 0}, {"waw_attach", 0}, {"waw_detach", 0}
        };

        void MarkModelArguments(const std::vector<gsc::Token>& tokens, std::vector<bool>& models)
        {
            for (const auto& ref : gsc::References(tokens))
            {
                if (ref.pointer)
                    continue;
                const auto name = gsc::Lower(ref.name);
                const auto call = std::ranges::find(modelArguments, name, &std::pair<std::string_view, int>::first);
                if (call == std::end(modelArguments) || ref.index + 3 >= tokens.size())
                    continue;
                // a lone literal as the first argument
                const auto i = ref.index + 2;
                if (tokens[i].kind == gsc::Kind::String && (tokens[i + 1].text == ")" || tokens[i + 1].text == ","))
                    models[i] = true;
            }
        }

        void MarkTagAssignments(const std::vector<gsc::Token>& tokens, std::vector<bool>& tags)
        {
            std::set<std::string, std::less<>> variables;
            for (std::size_t i = 1; i + 1 < tokens.size(); ++i)
                if (tags[i] && tokens[i].kind == gsc::Kind::Ident &&
                    (tokens[i - 1].text == "(" || tokens[i - 1].text == ",") &&
                    (tokens[i + 1].text == ")" || tokens[i + 1].text == ","))
                    variables.insert(tokens[i].Low());
            if (variables.empty())
                return;
            for (std::size_t i = 2; i < tokens.size(); ++i)
                if (tokens[i].kind == gsc::Kind::String && tokens[i - 1].text == "=" &&
                    tokens[i - 2].kind == gsc::Kind::Ident && variables.contains(tokens[i - 2].Low()) &&
                    (i < 3 || (tokens[i - 3].text != "." && tokens[i - 3].text != "]")))
                    tags[i] = true;
        }
    }

    std::string RewriteModelLiterals(std::string_view source, const ModelNames& renamed, const std::set<std::string, std::less<>>& weapons)
    {
        auto tokens = gsc::Tokenize(source);
        const auto model = [&](const auto& token)
        {
            return renamed.find(std::string_view(token.text).substr(1, token.text.size() - 2));
        };
        if (std::ranges::none_of(tokens, [&](const auto& token)
        {
            return token.kind == gsc::Kind::String && model(token) != renamed.end();
        }))
            return gsc::Emit(tokens);
        std::vector<bool> tags(tokens.size(), false);
        MarkTagArguments(tokens, tags);
        MarkTagAssignments(tokens, tags);
        // a name that is also a weapon (Insel der Toten's nsz_ww) is a model only as a model call's argument
        std::vector<bool> models(tokens.size(), false);
        if (!weapons.empty())
            MarkModelArguments(tokens, models);
        for (std::size_t i = 0; i < tokens.size(); ++i)
            if (!tags[i] && tokens[i].kind == gsc::Kind::String)
                if (const auto rename = model(tokens[i]); rename != renamed.end() && (models[i] || !weapons.contains(gsc::Lower(rename->first))))
                    tokens[i].text = '"' + rename->second + '"';
        return gsc::Emit(tokens);
    }
}
